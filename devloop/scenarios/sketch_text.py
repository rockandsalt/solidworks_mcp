# sketch shape "text" (IModelDoc2::InsertSketchText): placed by its lower-left
# corner at `start`, sized by height_mm, extruded as a boss, cut into a face,
# added to an existing sketch; refusals. Run with:
#   py devloop/mcp_client.py run devloop/scenarios/sketch_text.py

import re


def body():
    """All bodies' bounding box and volume: separate letters are separate bodies."""
    bs = mcp.call("inspect_model", what="bodies").json["bodies"]
    box = {"min": [min(b["bbox_mm"]["min"][i] for b in bs) for i in range(3)],
           "max": [max(b["bbox_mm"]["max"][i] for b in bs) for i in range(3)]}
    return box, sum(b["volume_mm3"] for b in bs)


def sketch_name(r):
    return re.search(r"\bSketch\d+", r.text).group(0)


# ---- Boss text on the Front plane --------------------------------------------
mcp.call("create_part")
r = mcp.call("sketch", shape="text", text="HI", start=[10, 5], height_mm=10, font="Arial")
print("   ", r.text)
assert 'drew the text "HI"' in r.text and "not counting its text; ready to extrude." in r.text, r.text
mcp.call("extrude_sketch", sketch_name=sketch_name(r), depth_mm=2)
box, small = body()
print("    10 mm text:", box, small)
# The baseline of the capitals at sketch y = 5, their tops height_mm above it
# (which model axis sketch y is depends on the template). Text's lower-left is
# `start`, plus the glyph's own side bearing.
near = lambda a, b: abs(a - b) < 1e-3
assert any(near(lo, 5) and near(hi, 15) for lo, hi in zip(box["min"], box["max"])), box
assert any(10 < lo < 12 for lo in box["min"]), box

# Twice the height: twice as big in the plane, four times the volume.
mcp.call("create_part")
r = mcp.call("sketch", shape="text", text="HI", start=[10, 5], height_mm=20, font="Arial")
mcp.call("extrude_sketch", sketch_name=sketch_name(r), depth_mm=2)
box2, big = body()
print("    20 mm text:", box2, big)
assert any(near(lo, 5) and near(hi, 25) for lo, hi in zip(box2["min"], box2["max"])), box2
assert abs(big / small - 4) < 0.2, (small, big)

# ---- Defaults: at the origin, the document font ------------------------------
mcp.call("create_part")
r = mcp.call("sketch", shape="text", text="Ok")
mcp.call("extrude_sketch", sketch_name=sketch_name(r), depth_mm=1)
box, volume = body()
print("    default text:", box, volume)
assert volume > 0 and all(abs(c) < 10 for c in box["min"]), box

# ---- Cut into a face ---------------------------------------------------------
mcp.call("create_part")
mcp.call("sketch", shape="rectangle", width_mm=80, height_mm=30)
mcp.call("extrude_sketch", depth_mm=10)
_, block = body()
caps = mcp.call("inspect_model", what="faces", within="Boss-Extrude1", surface_type="plane", limit=1).json["faces"]
r = mcp.call("sketch", shape="text", text="SW", on=caps[0]["id"], height_mm=12)
print("   ", r.text)
mcp.call("extrude_sketch", sketch_name=sketch_name(r), cut=True, depth_mm=1)
_, cut = body()
print("    cut removed", block - cut, "mm3")
assert 0 < block - cut < 80 * 30, (block, cut)

# ---- Into an existing sketch, with a circle ----------------------------------
# Beside the circle: one extrude makes the disc and the letter. Inside it,
# SolidWorks refuses the whole-sketch extrude (seen 2026-12-24).
for start, extrudes in [([50, 0], True), ([-10, -10], False)]:
    mcp.call("create_part")
    r = mcp.call("sketch", shape="circle", center=[0, 0], radius_mm=40)
    name = sketch_name(r)
    r = mcp.call("sketch", shape="text", text="A", sketch_name=name, start=start, height_mm=20)
    assert f"in {name}." in r.text and "segment:" in r.text, r.text
    assert "unless the text is inside a closed profile" in r.text, r.text
    r = mcp.call("extrude_sketch", sketch_name=name, depth_mm=5, expect_error=not extrudes)
    if extrudes:
        _, volume = body()
        assert volume > 3.14159 * 1600 * 5, volume
    else:
        assert "text can't be inside another closed profile" in r.text, r.text

# The circle drawn after the text: the reply still knows of the text.
mcp.call("create_part")
name = sketch_name(mcp.call("sketch", shape="text", text="A", height_mm=20))
r = mcp.call("sketch", shape="circle", sketch_name=name, center=[5, 5], radius_mm=40)
assert "unless the text is inside a closed profile" in r.text, r.text

# ---- A font that isn't installed: refused, and the text taken back ------------
mcp.call("create_part")
name = sketch_name(mcp.call("sketch", shape="circle", center=[0, 0], radius_mm=40))
r = mcp.call("sketch", shape="text", text="A", sketch_name=name, font="No Such Font", expect_error=True)
assert "isn't installed" in r.text, r.text
segments = mcp.call("inspect_sketch", sketch_name=name).json["segments"]
assert len(segments) == 1, segments
mcp.call("extrude_sketch", sketch_name=name, depth_mm=5)

# ---- The longest text --------------------------------------------------------
mcp.call("create_part")
r = mcp.call("sketch", shape="text", text="A" * 200)
mcp.call("extrude_sketch", sketch_name=sketch_name(r), depth_mm=1)

# ---- Refusals ----------------------------------------------------------------
for why, args in [
    ("text is empty", dict(text=" ")),
    ("must be one line", dict(text="A\nB")),
    ("at most 200 characters", dict(text="A" * 201)),
    ("doesn't take construction", dict(text="A", construction=True)),
    ("doesn't take sketch_3d", dict(text="A", sketch_3d=True, start=[0, 0, 0])),
    ("must be a positive number", dict(text="A", height_mm=-1)),
]:
    r = mcp.call("sketch", shape="text", expect_error=True, **args)
    assert why in r.text, (args, r.text)
