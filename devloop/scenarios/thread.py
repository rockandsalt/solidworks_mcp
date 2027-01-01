# cut_thread: shafts and holes, free ends and shoulders, left-handed, inch,
# lengths, checked by the volume removed; refusals must leave the part as it
# was. Run with:
#   py devloop/mcp_client.py run devloop/scenarios/thread.py

import math
import re


def volume():
    [b] = mcp.call("inspect_model", what="bodies").json["bodies"]
    return b["volume_mm3"]


def edge(radius, end):
    """The circular edge of that radius at the lowest / highest end (Top's normal is an axis)."""
    circles = [e for e in mcp.call("inspect_model", what="edges").json["edges"]
               if e.get("radius_mm") and abs(e["radius_mm"] - radius) < 1e-6]
    circles.sort(key=lambda e: sum(e["center_mm"]))
    return circles[0 if end == "low" else -1]["id"]


def disc(radius, depth, cut=False, new=False):
    if new:
        mcp.call("create_part")
    mcp.call("sketch", shape="circle", plane="top", center=[0, 0, 0], radius_mm=radius)
    mcp.call("extrude_sketch", depth_mm=depth, cut=cut)


def undo_thread(r, before):
    mcp.call("delete_features", features=[re.search(r"Thread\d+", r.text).group(0)])
    assert abs(volume() - before) < 0.01


def cut(radius, end, size, turns, pitch, **kwargs):
    """Cuts a thread and checks its removed volume: the groove's 60 degree
    profile is about 0.32 pitch^2 (0.27 inside), swept round `turns` times."""
    before = volume()
    r = mcp.call("cut_thread", edge=edge(radius, end), size=size, **kwargs)
    removed = before - volume()
    expected = 2 * math.pi * radius * 0.3 * pitch ** 2 * turns
    assert 0.6 * expected < removed < 1.3 * expected, f"{r.text}: removed {removed}, expected about {expected}"
    return r, before, removed


def refused(what, message, **kwargs):
    before = volume()
    r = mcp.call("cut_thread", expect_error=True, **kwargs)
    assert message in r.text, f"{what}: {r.text}"
    assert abs(volume() - before) < 0.01, what


# ---- A 10 mm shaft on a plate --------------------------------------------------
disc(20, 5, new=True)
disc(5, 25)
r, before, right = cut(5, "high", "M10x1.5", 12.3, 1.5)
assert "M10x1.5 external thread, 18.5 mm long, on a 10 mm" in r.text and "Note" not in r.text, r.text
undo_thread(r, before)

r, before, left = cut(5, "high", "M10x1.5", 5, 1.5, length_mm=6, left_handed=True)
assert "left-handed external thread, 6 mm long" in r.text, r.text
# Offset inward instead of outward, the thread would start a pitch inside the
# shaft's end: 5 whole turns, 100.5 mm3 (seen 2026-12-25).
assert 81 < left < 95, left
undo_thread(r, before)

top = edge(5, "high")
refused("a size that doesn't exist", "there are: M1.2x0.25", edge=top, size="M10x1.3")
refused("into the shoulder", "at most 18.5 mm", edge=top, size="M10x1.5", length_mm=20)
r, before, _ = cut(5, "low", "M10x1.5", 13.3, 1.5)  # starts at the shoulder, runs out of the end
assert "20 mm long" in r.text, r.text
undo_thread(r, before)
mcp.call("fillet_edges", edges=[edge(5, "low")], radius_mm=1)
r, before, _ = cut(5, "high", "M10x1.5", 11.7, 1.5)
assert "17.5 mm long" in r.text, r.text  # one pitch before the fillet
undo_thread(r, before)
refused("no pitch", "with its pitch", edge=top, size="M10")

# ---- A tap drill hole and a hole too large --------------------------------------
disc(15, 12, new=True)
disc(4.25, 12, cut=True)
r, before, _ = cut(4.25, "high", "M10x1.5", 8, 1.5)
assert "internal thread, 12 mm long, in a 8.5 mm" in r.text and "Note" not in r.text, r.text
mcp.call("render_views", views=["front", "isometric"], section={"normal": [1, 0, 0]})
undo_thread(r, before)
for end in ("high", "low"):  # the same, into a hole: 76.3 mm3 if it started inside
    r, before, removed = cut(4.25, end, "M10x1.5", 4, 1.5, length_mm=6)
    assert 65 < removed < 70, (end, removed)
    undo_thread(r, before)
r, _, _ = cut(4.25, "low", "1/2-13", 6, 25.4 / 13)
assert "0.5000-13 internal" in r.text and "Note" in r.text, r.text

# ---- Rounded and chamfered shaft ends; a blind hole (its bottom stops the thread) -----------
disc(5, 20, new=True)
mcp.call("fillet_edges", edges=[edge(5, "high")], radius_mm=1)
for end in ("high", "low"):  # 245.8 mm3 without a full first turn, 17.5 mm if taken for a shoulder
    r, before, removed = cut(5, end, "M10x1.5", 12.7, 1.5)
    assert "19 mm long" in r.text and removed > 252, (r.text, removed)
    undo_thread(r, before)
refused("too long", "at most 19 mm", edge=edge(5, "high"), size="M10x1.5", length_mm=50)

disc(5, 20, new=True)
mcp.call("chamfer_edges", edges=[edge(5, "high")], distance_mm=1)
r, _, _ = cut(5, "high", "M10x1.5", 12.7, 1.5)
assert "19 mm long" in r.text, r.text
mcp.call("render_views", views=["front", "isometric"])

disc(15, 20, new=True)
disc(4.25, 12, cut=True)
r, _, _ = cut(4.25, "low", "M10x1.5", 8, 1.5)
assert "internal thread, 10.5 mm long" in r.text, r.text

# ---- Slanted ends: a plane 20 mm up, tilted 20 degrees about an axis through its middle ------
def tilted_plane():
    r = mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "top", "offset_mm": 20}])
    up = re.search(r"[Cc]reated (\S+)", r.text).group(1)
    planes = {f["name"]: f["id"] for f in mcp.call("inspect_model", what="features").json["features"]}
    r = mcp.call("sketch", shape="line", on=planes[up], points=[[-20, 0], [20, 0]])
    line = re.search(r"line:\d+", r.text).group(0)
    r = mcp.call("create_reference_geometry", geometry="plane",
                 references=[{"entity": planes[up], "angle_deg": 20}, line])
    return re.search(r"[Cc]reated (\S+)", r.text).group(1)


def slant(radius):
    return radius * math.tan(math.radians(20))


# A shaft: the thread runs right out of the slanted end, 20 + 1.82 mm away.
mcp.call("create_part")
plane = tilted_plane()
mcp.call("sketch", shape="circle", plane="top", center=[0, 0, 0], radius_mm=5)
mcp.call("extrude_sketch", up_to=plane)
r, _, _ = cut(5, "low", "M10x1.5", 13.3, 1.5)
length = float(re.search(r"([\d.]+) mm long", r.text).group(1))
assert abs(length - 20 - slant(5)) < 0.02, r.text

# A blind hole: a pitch before the near side of its slanted bottom.
disc(15, 40, new=True)
plane = tilted_plane()
mcp.call("sketch", shape="circle", plane="top", center=[0, 0, 0], radius_mm=4.25)
mcp.call("extrude_sketch", cut=True, up_to=plane)
r, _, _ = cut(4.25, "low", "M10x1.5", 11.3, 1.5)
length = float(re.search(r"([\d.]+) mm long", r.text).group(1))
assert abs(length - 20 + slant(4.25) + 1.5) < 0.02, r.text

# ---- A relief groove before a shoulder: narrower than a pitch, the thread stops short of it -----
def plate_top():
    """The area of the plate's top, which a thread that runs into it cuts."""
    [a] = [f["area_mm2"] for f in mcp.call("inspect_model", what="faces", surface_type="plane").json["faces"]
           if 1100 < f["area_mm2"] < 1250]
    return a


for groove, from_end, from_groove in ((1, "18.5 mm long", 13), (2, "20 mm long", 13.3)):
    disc(20, 5, new=True)
    disc(4, 5 + groove)
    [neck] = [f["id"] for f in mcp.call("inspect_model", what="faces", surface_type="plane").json["faces"]
              if abs(f["area_mm2"] - 16 * math.pi) < 0.01]
    mcp.call("sketch", shape="circle", on=neck, center=[0, 0], radius_mm=5)
    mcp.call("extrude_sketch", depth_mm=20)
    top = plate_top()
    for end, expected, turns in (("high", from_end, 12.7), ("low", "20 mm long", from_groove)):
        r, before, _ = cut(5, end, "M10x1.5", turns, 1.5)
        assert expected in r.text, (groove, end, r.text)
        assert abs(plate_top() - top) < 0.01, (groove, end, "cut into the shoulder", top, plate_top())
        undo_thread(r, before)

print("thread: all checks passed")
