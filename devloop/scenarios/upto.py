# extrude_sketch / edit_extrude `up_to` and `offset_mm` (docs/notes/architecture.md,
# editing.md): bosses and cuts up to a face, a plane, a body and a curved face,
# offsets before and beyond, targets on either side of the sketch, and refusals
# that leave the part as it was. Run with:
#   py devloop/mcp_client.py run devloop/scenarios/upto.py
#
# The Front Plane faces +X here (docs/notes/devloop.md). A 40 x 40 x 10 wall
# stands at x 30..40; 10 x 10 profiles are drawn on the Front Plane.

import math
import re


def bodies():
    return mcp.call("inspect_model", what="bodies").json["bodies"]


def features():
    return [f["name"] for f in mcp.call("inspect_model", what="features").json["features"]]


def x_range(b):
    return round(b["bbox_mm"]["min"][0], 3), round(b["bbox_mm"]["max"][0], 3)


def ranges():
    return sorted(x_range(b) for b in bodies())


def total():
    return sum(b["volume_mm3"] for b in bodies())


def wall_face(x):
    """The wall's (flat) face at this x."""
    [f] = [f["id"] for f in mcp.call("inspect_model", what="faces", surface_type="plane", limit=500).json["faces"]
           if abs(abs(f["normal"][0]) - 1) < 1e-6 and abs(f["point_on_plane_mm"][0] - x) < 1e-6 and f["area_mm2"] > 1000]
    return f


def wall_body():
    [b] = [b["id"] for b in bodies() if x_range(b) == (30, 40)]
    return b


def close(a, b):
    return abs(a - b) <= 1e-3 * max(1.0, abs(b))


def name_of(r):
    return re.search(r"[Cc]reated (\S+)", r.text).group(1)


def undo_feature(r):
    mcp.call("delete_features", features=[name_of(r)])


def refused(tool, text, **args):
    before = features(), ranges(), total()
    r = mcp.call(tool, expect_error=True, **args)
    assert text in r.text, r.text
    now = features(), ranges(), total()
    assert now[:2] == before[:2] and close(now[2], before[2]), (r.text, before, now)


mcp.call("create_part")
AHEAD = name_of(mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 30}]))
BEHIND = name_of(mcp.call("create_reference_geometry", geometry="plane",
                          references=[{"entity": "front", "offset_mm": 30, "flip": True}]))
planes = {f["name"]: f for f in mcp.call("inspect_model", what="features").json["features"]}
print("    planes:", planes[AHEAD], planes[BEHIND])
mcp.call("sketch", shape="rectangle", on=planes[AHEAD]["id"], width_mm=40, height_mm=40)
mcp.call("extrude_sketch", depth_mm=10)
assert ranges() == [(30, 40)], ranges()
r = mcp.call("sketch", shape="rectangle", plane="front", width_mm=10, height_mm=10)
PROFILE = re.search(r"Sketch\d+", r.text).group(0)

# ---- Bosses --------------------------------------------------------------------

for target, args, expected in [
    (lambda: wall_face(30), {}, (0, 30)),
    (lambda: wall_face(30), dict(offset_mm=4), (0, 26)),
    (lambda: wall_face(30), dict(offset_mm=-4), (0, 34)),
    (lambda: wall_face(40), {}, (0, 40)),
    (wall_body, {}, (0, 30)),
    (lambda: AHEAD, {}, (0, 30)),
    (lambda: planes[AHEAD]["id"], dict(offset_mm=4), (0, 26)),
    (lambda: BEHIND, {}, (-30, 0)),
    (lambda: BEHIND, dict(offset_mm=4), (-26, 0)),
    (lambda: BEHIND, dict(offset_mm=-4), (-34, 0)),
]:
    r = mcp.call("extrude_sketch", sketch_name=PROFILE, up_to=target(), merge=False, **args)
    assert ranges() == sorted([(30, 40), expected]), (r.text, ranges(), expected)
    print("    ", r.text)
    assert ("reversed" in r.text) == (expected[0] < 0 and "offset_mm" in args), r.text
    undo_feature(r)

r = mcp.call("extrude_sketch", sketch_name=PROFILE, up_to=wall_body())  # merged
assert ranges() == [(0, 40)] and close(total(), 19000), (ranges(), total())
undo_feature(r)

# ---- Cuts ----------------------------------------------------------------------

for args, removed in [({}, 1000), (dict(offset_mm=4), 600)]:
    r = mcp.call("extrude_sketch", cut=True, sketch_name=PROFILE, up_to=wall_face(40), **args)
    print("    ", r.text)
    assert close(total(), 16000 - removed), (r.text, total())
    undo_feature(r)

# ---- Refusals --------------------------------------------------------------------

face = wall_face(30)
edge = mcp.call("inspect_model", what="edges").json["edges"][0]["id"]
# SolidWorks would end 40 mm beyond the face.
refused("extrude_sketch", "reaches back to the sketch plane", sketch_name=PROFILE, up_to=face, offset_mm=40)
refused("extrude_sketch", "reaches back to the sketch plane", sketch_name=PROFILE, up_to=BEHIND, offset_mm=30)
refused("extrude_sketch", "isn't a face, plane or body", sketch_name=PROFILE, up_to=edge)
refused("extrude_sketch", "not a body", sketch_name=PROFILE, up_to=wall_body(), offset_mm=1)
refused("extrude_sketch", "up_to replaces", sketch_name=PROFILE, up_to=face, depth_mm=5)
refused("extrude_sketch", "SolidWorks couldn't extrude", sketch_name=PROFILE, up_to="front")
refused("extrude_sketch", "goes with up_to", sketch_name=PROFILE, depth_mm=5, offset_mm=1)

# ---- edit_extrude ------------------------------------------------------------------

post = name_of(mcp.call("extrude_sketch", sketch_name=PROFILE, depth_mm=5, merge=False))


def edited(expected, text, **args):
    r = mcp.call("edit_extrude", feature=post, **args)
    print("    ", r.text)
    assert text in r.text and ranges() == sorted([(30, 40), expected]), (r.text, ranges())


edited((0, 30), "now up to surface", up_to=wall_face(30))
edited((0, 40), "now up to surface", up_to=wall_face(40))  # another face, same end condition
edited((0, 26), "now offset from surface (4 mm before it)", up_to=wall_face(30), offset_mm=4)
edited((0, 34), "now offset from surface (4 mm beyond it)", up_to=AHEAD, offset_mm=-4)
j = mcp.call("inspect_feature", feature=post).json["definition"]["direction1"]
assert j == {"end_condition": "offset from surface", "offset_mm": -4.0}, j
refused("edit_extrude", "reaches back to the sketch plane", feature=post, up_to=AHEAD, offset_mm=40)
refused("edit_extrude", "doesn't end at a depth", feature=post, depth_mm=40)  # would skip the offset check
refused("edit_extrude", "up_to replaces", feature=post, up_to=AHEAD, end_condition="blind")
edited((-26, 0), "reversed", up_to=BEHIND, offset_mm=4)  # the other side by itself
refused("edit_extrude", "unchanged", feature=post, up_to=AHEAD, offset_mm=4, reverse_direction=True)
assert "4 mm before it" in mcp.call("edit_extrude", feature=post).text
edited((0, 30), "now up to body", up_to=wall_body())
# The post's own cap isn't there yet when the post is built.
[cap] = [f["id"] for f in mcp.call("inspect_model", what="faces", surface_type="plane", limit=500).json["faces"]
         if f["area_mm2"] < 101 and abs(f["point_on_plane_mm"][0]) < 1e-6 and abs(abs(f["normal"][0]) - 1) < 1e-6]
refused("edit_extrude", "earlier feature", feature=post, up_to=cap)
edited((0, 5), "now blind 5 mm", end_condition="blind", depth_mm=5)

# ---- Up to a curved face ---------------------------------------------------------
# A cylinder of radius 10 along the profile's plane, its axis 30 mm ahead.

mcp.call("create_part")
r = mcp.call("sketch", shape="circle", plane="top", center=[30, 0, 0], radius_mm=10)
mcp.call("extrude_sketch", depth_mm=60, mid_plane=True)
box = bodies()[0]
print("    cylinder:", box)
assert x_range(box) == (20, 40), box
[side] = [f["id"] for f in mcp.call("inspect_model", what="faces", surface_type="cylinder").json["faces"]]
r = mcp.call("sketch", shape="rectangle", plane="front", width_mm=10, height_mm=10)
PROFILE = re.search(r"Sketch\d+", r.text).group(0)
# Up to the near side: 30 - sqrt(100 - y^2) over y -5..5, times 10.
under = 10 * (300 - (5 * math.sqrt(75) + 100 * math.asin(0.5)))
for args in ({}, dict(offset_mm=2)):
    r = mcp.call("extrude_sketch", up_to=side, merge=False, sketch_name=PROFILE, **args)
    [b] = [b for b in bodies() if x_range(b)[0] == 0]
    print("    ", r.text, b["volume_mm3"], "up to the face:", under)
    assert ("wasn't checked" in r.text) == bool(args), r.text
    if not args:
        assert close(b["volume_mm3"], under), b
    else:  # a cylinder of radius 12
        assert close(b["volume_mm3"], 10 * (300 - (5 * math.sqrt(119) + 144 * math.asin(5 / 12)))), b
    undo_feature(r)

# Before a plane 60 mm ahead, tilted 20 degrees: made, with a warning.
ahead = name_of(mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 60}]))
ahead = {f["name"]: f["id"] for f in mcp.call("inspect_model", what="features").json["features"]}[ahead]
r = mcp.call("sketch", shape="line", on=ahead, points=[[-20, 0], [20, 0]])
line = re.search(r"line:\d+", r.text).group(0)
tilted = name_of(mcp.call("create_reference_geometry", geometry="plane",
                          references=[{"entity": ahead, "angle_deg": 20}, line]))
for args in ({}, dict(offset_mm=2)):
    r = mcp.call("extrude_sketch", up_to=tilted, merge=False, sketch_name=PROFILE, **args)
    print("    ", r.text)
    [b] = [b for b in bodies() if x_range(b)[0] == 0]
    # The offset is square to the plane, so it's longer along the extrude.
    length = 60 - args.get("offset_mm", 0) / math.cos(math.radians(20))
    assert close(b["volume_mm3"], 100 * length), (b, length)
    assert ("wasn't checked" in r.text) == bool(args), r.text
    undo_feature(r)

print("upto: all checks passed")
