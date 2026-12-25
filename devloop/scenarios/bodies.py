# combine_bodies, split_bodies, move_copy_bodies and merge=false (extrude, revolve,
# sweep, loft):
# overlapping boxes kept apart, joined, subtracted and intersected (volumes);
# split by a plane, a face and a sketch, all bodies or one; moved, turned about
# each model axis, moved along lines and between points, and copied (centers of mass);
# split by a surface body, pieces saved to files; refusals that must leave nothing
# behind. Run with:
#   py devloop/mcp_client.py run devloop/scenarios/bodies.py
#
# Sketches are on the Front plane; positions are checked along the model axes
# that its sketch x and y turn out to have.

import math
import os
import re
import subprocess
import tempfile
from pathlib import Path

SWCOM = Path(__file__).resolve().parent.parent / "swcom.ps1"
TOL = 1e-3


def bodies():
    return mcp.call("inspect_model", what="bodies").json["bodies"]


def volumes():
    return sorted(b["volume_mm3"] for b in bodies())


def check_volumes(expected, what):
    got = volumes()
    assert len(got) == len(expected) and all(
        abs(g - e) <= TOL * e for g, e in zip(got, sorted(expected))), f"{what}: {got}, expected {expected}"


def body(volume):
    """The id of the one body with this volume."""
    [b] = [b for b in bodies() if abs(b["volume_mm3"] - volume) <= TOL * volume]
    return b["id"]


def middle(b):
    return [(lo + hi) / 2 for lo, hi in zip(b["bbox_mm"]["min"], b["bbox_mm"]["max"])]


def middle_of(volume):
    return next(middle(b) for b in bodies() if b["id"] == body(volume))


def close(a, b):
    return all(abs(x - y) < 1e-3 for x, y in zip(a, b))


def features():
    return [f["name"] for f in mcp.call("inspect_model", what="features").json["features"]]


def last_id():
    return mcp.call("inspect_model", what="features").json["features"][-1]["id"]


def box(x0, x1, depth=10, height=20, **extrude):
    """A box from sketch x0 to x1, `height` high."""
    mcp.call("sketch", shape="line", closed=True, points=[[x0, 0], [x1, 0], [x1, height], [x0, height]])
    return mcp.call("extrude_sketch", depth_mm=depth, **extrude)


def refused(tool, text, **args):
    before = features(), volumes()
    r = mcp.call(tool, expect_error=True, **args)
    assert r.is_error and text in r.text, r.text
    assert (features(), volumes()) == before, r.text


def undo_feature(name):
    mcp.call("delete_features", features=[name])


def name_of(r):
    return r.text.split("created ")[1].split(":")[0]


# ---- Extruding without merging ----------------------------------------------

mcp.call("create_part")
box(0, 40)                      # A: 8000
r = box(30, 60, merge=False)    # B: 6000, overlaps A by 2000
assert "as a separate body" in r.text, r.text
check_volumes([8000, 6000], "merge=false")
box(200, 210)                   # C: 2000, apart
A, B, C = body(8000), body(6000), body(2000)

# ---- Combine ------------------------------------------------------------------

for op, args, expected in [
    ("add", dict(bodies=[A, B]), [12000, 2000]),
    ("subtract", dict(main_body=A, bodies=[B]), [6000, 2000]),
    ("common", dict(bodies=[A, B]), [2000, 2000]),
]:
    r = mcp.call("combine_bodies", operation=op, **args)
    assert r.text.startswith("created Combine") and "2 solid bodies" in r.text, r.text
    check_volumes(expected, op)
    undo_feature(name_of(r))
    check_volumes([8000, 6000, 2000], f"{op} deleted")
    A, B, C = body(8000), body(6000), body(2000)

refused("combine_bodies", "touch or overlap", operation="add", bodies=[A, C])
refused("combine_bodies", "common volume", operation="common", bodies=[A, C])
# SolidWorks makes a feature that only deletes C, also next to a B that does cut.
refused("combine_bodies", "don't overlap the main body", operation="subtract", main_body=A, bodies=[C])
refused("combine_bodies", f"body 2 = {C}", operation="subtract", main_body=A, bodies=[B, C])
refused("combine_bodies", "main_body", operation="subtract", bodies=[C])
r = box(-10, 0, height=10, merge=False)    # touches A's side, shares no volume
refused("combine_bodies", "don't overlap the main body", operation="subtract", main_body=body(8000), bodies=[body(1000)])
undo_feature(re.search(r"created (\S+)", r.text).group(1))
A, B, C = body(8000), body(6000), body(2000)

# ---- Move, copy -----------------------------------------------------------------

start = middle_of(8000)
r = mcp.call("move_copy_bodies", bodies=[A], translate_mm=[1, 50, 3])
assert close(middle_of(8000), [start[0] + 1, start[1] + 50, start[2] + 3]), middle_of(8000)
undo_feature(name_of(r))


def turned(p, axis, about):
    """p a quarter turn (right-hand rule) about a model axis through `about`."""
    d = [a - b for a, b in zip(p, about)]
    j, k = (axis + 1) % 3, (axis + 2) % 3
    out = d[:]
    out[j], out[k] = -d[k], d[j]
    return [a + b for a, b in zip(out, about)]


about = [7, 11, 13]
for axis in range(3):
    r = mcp.call("move_copy_bodies", bodies=[body(8000)], rotate_about_mm=about,
                 rotate_deg=[90 if i == axis else 0 for i in range(3)])
    assert close(middle_of(8000), turned(start, axis, about)), (axis, middle_of(8000))
    undo_feature(name_of(r))
# z first, then y, then x.
r = mcp.call("move_copy_bodies", bodies=[body(8000)], rotate_deg=[90, 90, 90])
expected = turned(turned(turned(start, 2, [0] * 3), 1, [0] * 3), 0, [0] * 3)
assert close(middle_of(8000), expected), (middle_of(8000), expected)
undo_feature(name_of(r))

r = mcp.call("move_copy_bodies", bodies=[body(8000)], translate_mm=[0, 0, 100], copies=2)
check_volumes([8000, 8000, 8000, 6000, 2000], "two copies")
undo_feature(name_of(r))
A = body(8000)
refused("move_copy_bodies", "not both", bodies=[A], translate_mm=[1, 0, 0], rotate_deg=[90, 0, 0])
refused("move_copy_bodies", "nothing to do", bodies=[A])
refused("move_copy_bodies", "bodies x copies", bodies=[A, body(6000)], copies=251)

# A copy in place keeps what a subtract uses up.
r = mcp.call("move_copy_bodies", bodies=[body(6000)], copies=1)
# The original or its copy: they are the same.
B = next(b["id"] for b in bodies() if abs(b["volume_mm3"] - 6000) < 6)
r2 = mcp.call("combine_bodies", operation="subtract", main_body=body(8000), bodies=[B])
check_volumes([6000, 6000, 2000], "subtract with a kept tool")
undo_feature(name_of(r2))
undo_feature(name_of(r))

# ---- Split ------------------------------------------------------------------------

mcp.call("sketch", shape="line", points=[[15, -10], [15, 30]])
line = features()[-1]
r = mcp.call("split_bodies", sketch_name=line)
assert r.text.startswith("created Split1: split every solid body it cuts with"), r.text
check_volumes([3000, 5000, 6000, 2000], "split by a sketch")
undo_feature("Split1")

mcp.call("create_part")
box(0, 40)
box(100, 110, depth=4)
[low] = [f["id"] for f in mcp.call("inspect_model", what="faces", within=body(800), limit=20).json["faces"]
         if abs(f["area_mm2"] - 200) < 1e-6 and any(
             abs(abs(n) - 1) < 1e-9 and abs(abs(p) - 4) < 1e-6 for n, p in zip(f["normal"], f["point_on_plane_mm"]))]
r = mcp.call("split_bodies", plane=low)
check_volumes([800, 3200, 4800], "split by a face of another body")
undo_feature(name_of(r))
mcp.call("create_part")
mcp.call("sketch", shape="rectangle", width_mm=40, height_mm=20)
mcp.call("extrude_sketch", depth_mm=10, mid_plane=True)
box(100, 110, merge=False)
refused("split_bodies", "given bodies", plane="front", bodies=[body(2000)])
refused("split_bodies", "doesn't cut body 2", plane="front", bodies=[body(8000), body(2000)])
mcp.call("split_bodies", plane="front", bodies=[body(8000)])
check_volumes([4000, 4000, 2000], "one body split by a default plane")

# ---- Move along lines, between points ------------------------------------------------

mcp.call("create_part")
box(0, 40)
box(100, 110, merge=False)


def edges():
    return [e for e in mcp.call("inspect_model", what="edges", limit=100).json["edges"] if e["type"] == "line"]


def moved(start, step):
    got = middle_of(8000)
    assert close(got, [a + b for a, b in zip(start, step)]), (got, start, step)


start = middle_of(8000)
# Every edge of the other body: along it from its start to its end.
seen = set()
for e in edges():
    way = [b - a for a, b in zip(e["start_mm"], e["end_mm"])]
    unit = tuple(round(w / e["length_mm"]) for w in way)
    if unit in seen:
        continue
    seen.add(unit)
    r = mcp.call("move_copy_bodies", bodies=[body(8000)], along=e["id"], distance_mm=-7)
    moved(start, [-7 * u for u in unit])
    undo_feature(name_of(r))
assert len(seen) >= 3, seen

e1, e2 = edges()[0], edges()[-1]
step = [b - a for a, b in zip(e1["start_mm"], e2["end_mm"])]
r = mcp.call("move_copy_bodies", bodies=[body(8000)], from_point=e1["start_vertex"], to_point=e2["end_vertex"])
moved(start, step)
undo_feature(name_of(r))

r = mcp.call("sketch", shape="line", points=[[0, 0], [30, 40]])
line = re.search(r"\bline:\d+", r.text).group(0)
ends = re.findall(r"\bpoint:\d+", r.text)[:2]
info = mcp.call("inspect_sketch", sketch_name=re.search(r"Sketch\d+", r.text).group(0)).json
axes = info["sketch_axes"]
way = [30 * x + 40 * y for x, y in zip(axes["x"], axes["y"])]
r = mcp.call("move_copy_bodies", bodies=[body(8000)], along=line, distance_mm=25)
moved(start, [w / 2 for w in way])
undo_feature(name_of(r))
r = mcp.call("move_copy_bodies", bodies=[body(8000)], from_point=ends[0], to_point=ends[1])
moved(start, way)
undo_feature(name_of(r))

mcp.call("create_reference_geometry", geometry="axis", references=[{"entity": "front"}, {"entity": "top"}])
axis = features()[-1]
r = mcp.call("move_copy_bodies", bodies=[body(8000)], along=axis, distance_mm=9)
got = middle_of(8000)
assert abs(math.dist(got, start) - 9) < 1e-3, (got, start)
undo_feature(name_of(r))
mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 20}])
refused("move_copy_bodies", "isn't a reference axis", bodies=[body(8000)], along=features()[-1], distance_mm=5)

# ---- merge=false for revolve, sweep and loft -------------------------------------------

mcp.call("create_part")
box(0, 40)


def separate(tool, volume, **args):
    r = mcp.call(tool, merge=False, **args)
    assert "as a separate body" in r.text, r.text
    check_volumes([8000, volume], f"{tool} merge=false")
    undo_feature(re.search(r"created (\S+)", r.text).group(1))
    check_volumes([8000], f"{tool} deleted")
    r = mcp.call(tool, expect_error=True, merge=False, cut=True, **args)
    assert r.is_error and "merge isn't for cuts" in r.text, r.text


mcp.call("sketch", shape="line", points=[[0, 0], [0, 30]], construction=True)
axis_sketch = features()[-1]
mcp.call("sketch", shape="line", sketch_name=axis_sketch, closed=True, points=[[0, 0], [5, 0], [5, 30], [0, 30]])
separate("revolve_sketch", math.pi * 25 * 30, sketch_name=axis_sketch)
mcp.call("sketch", shape="line", points=[[-10, 10], [50, 10]])
separate("sweep_sketch", math.pi * 4 * 60, path=features()[-1], circle_diameter_mm=4)
mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 20}])
plane = last_id()
profiles = []
for where in (dict(plane="front"), dict(on=plane)):
    mcp.call("sketch", shape="circle", **where, center=[20, 10], radius_mm=5)
    profiles.append(features()[-1])
separate("loft_sketch", math.pi * 25 * 20, profiles=profiles)

# ---- Split with a surface body, pieces saved to files ------------------------------------

mcp.call("create_part")
box(0, 40)
mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 4}])
plane = last_id()
mcp.call("sketch", shape="line", closed=True, on=plane, points=[[-5, -5], [45, -5], [45, 25], [-5, 25]])
with tempfile.TemporaryDirectory() as tmp:
    # No tool makes surfaces.
    code = Path(tmp) / "surface.ps1"
    code.write_text("""$doc = Com $sw ActiveDoc -Get
[void](Com $doc ClearSelection2 @($true))
[void](Com (Com $doc FeatureByPositionReverse @(0)) Select2 @($false, 1))
Com $doc InsertPlanarRefSurface
""")
    p = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(SWCOM),
                        "-CodeFile", str(code)], capture_output=True, text=True, timeout=90)
    assert p.returncode == 0 and "True" in p.stdout, (p.stdout, p.stderr)
    [sheet] = [b["id"] for b in bodies() if not b["solid"]]
    solids = lambda: sorted(b["volume_mm3"] for b in bodies() if b["solid"])
    [solid] = [b["id"] for b in bodies() if b["solid"]]
    r = mcp.call("split_bodies", expect_error=True, plane=solid)
    assert r.is_error and "that is a solid body" in r.text, r.text
    r = mcp.call("split_bodies", plane=sheet)
    got = solids()
    assert len(got) == 2 and close(got, [3200, 4800]), got
    undo_feature(name_of(r))
    # SolidWorks splits nothing with a plane that a surface body lies in.
    r = mcp.call("split_bodies", expect_error=True, plane=plane)
    assert r.is_error and "split with the surface body" in r.text, r.text

    mcp.call("create_part")
    box(0, 40)
    mcp.call("create_reference_geometry", geometry="plane", references=[{"entity": "front", "offset_mm": 4}])
    plane = last_id()
    r = mcp.call("split_bodies", expect_error=True, plane=plane, save_folder=tmp)
    assert r.is_error and "save it first" in r.text, r.text
    assert close(solids(), [8000]), solids()
    part = os.path.join(tmp, "whole.SLDPRT")
    mcp.call("save_document", path=part)
    r = mcp.call("split_bodies", plane=plane, save_folder=tmp)
    pieces = [os.path.join(tmp, f"whole {n}.SLDPRT") for n in (1, 2)]
    assert all(os.path.isfile(f) and f.lower() in r.text.lower() for f in pieces), r.text
    assert "2 solid bodies" in r.text, r.text
    named = {b["name"]: b["volume_mm3"] for b in bodies() if b["solid"]}
    split = name_of(r)
    undo_feature(split)
    # Never over existing files.
    r = mcp.call("split_bodies", expect_error=True, plane=plane, save_folder=tmp)
    assert r.is_error and "already exists" in r.text and close(solids(), [8000]), r.text
    mcp.call("close_document", discard_changes=True)
    # Each file holds the piece the reply said.
    for n, f in enumerate(pieces, 1):
        mcp.call("open_document", path=f)
        got = solids()
        assert len(got) == 1 and abs(got[0] - named[f"{split}[{n}]"]) < 1, (got, named)
        mcp.call("close_document", discard_changes=True)
