# save_document / open_document against real SolidWorks: save in place and
# Save As, exports, copies, refusing to overwrite, opening (and re-activating)
# parts, an assembly and a drawing, read-only, and an assembly whose part has
# gone missing; a multi-sheet drawing's PDF (all / named sheets, color); STL quality and units; 3MF mesh and contents; new
# drawings from templates, sheet formats, paper sizes and unit systems
# (docs/notes/files.md). The assembly's components and the
# drawing's view are made through COM as in drawings.py. Run with:
#   py devloop/mcp_client.py run devloop/scenarios/files.py

import re
import struct
import subprocess
import time
import zipfile
import zlib
from pathlib import Path

SWCOM = Path(__file__).resolve().parent.parent / "swcom.ps1"


def com(code: str) -> str:
    """Runs PowerShell `code` against SolidWorks through swcom.ps1 (see there)."""
    script = mcp.run_dir / f"com-{len(list(mcp.run_dir.glob('com-*.ps1'))) + 1}.ps1"
    script.write_text(code, encoding="utf-8")
    p = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(SWCOM),
                        "-CodeFile", str(script)], capture_output=True, text=True, timeout=150)
    print(f"    com {script.name}: {p.stdout.strip()}")
    assert p.returncode == 0, f"{script.name} failed: {p.stderr.strip()}"
    return p.stdout.strip()


def sw_dialogs() -> list[str]:
    p = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                        str(SWCOM.parent / "sw.ps1"), "dialogs"], capture_output=True, text=True, timeout=60)
    return [line.strip() for line in p.stdout.splitlines() if line.strip()]


def no_dialog_left(timeout_s: float = 120) -> None:
    """No dialog open, waiting out the untitled notification that shows for a
    while early in a SolidWorks session (files.md)."""
    start = time.monotonic()
    while dialogs := sw_dialogs():
        assert time.monotonic() - start < timeout_s, f"dialogs still open: {dialogs}"
        time.sleep(2)


def x_extent():
    bodies = mcp.call("inspect_model", what="bodies").json["bodies"]
    assert len(bodies) == 1, bodies
    b = bodies[0]["bbox_mm"]
    return round(b["max"][0] - b["min"][0], 3)


def active():
    return mcp.call("get_active_document_name").text


def close_all():
    com("Com $sw CloseAllDocuments @($true) | Out-Null")


def pdf_pages(path: Path) -> int:
    """Page objects in a PDF, looking into compressed (object) streams too."""
    data = path.read_bytes()
    texts = [data]
    for stream in re.finditer(rb"stream\r?\n(.*?)endstream", data, re.S):
        try:
            texts.append(zlib.decompress(stream.group(1)))
        except zlib.error:
            pass
    pages = sum(len(re.findall(rb"/Type\s*/Page(?![a-zA-Z])", t)) for t in texts)
    print(f"    {path.name}: {pages} pages")
    return pages


def stl_info(path: Path) -> tuple[int, list[float]]:
    """Triangle count and sorted bounding box sides of a binary STL."""
    data = path.read_bytes()
    count = struct.unpack_from("<I", data, 80)[0]
    assert len(data) == 84 + 50 * count, (path, len(data), count)
    points = [struct.unpack_from("<3f", data, 84 + 50 * t + 12 + 12 * v) for t in range(count) for v in range(3)]
    sides = sorted(max(axis) - min(axis) for axis in zip(*points))
    print(f"    {path.name}: {count} triangles, {sides}")
    return count, sides


def model_3mf(path: Path) -> str:
    """The model XML of a 3MF."""
    with zipfile.ZipFile(path) as z:
        return z.read("3D/3dmodel.model").decode("utf-8")


def threemf_prefs() -> str:
    """The user's 3MF options: appearances, materials, decals."""
    return com("(636, 637, 638 | % { Com $sw GetUserPreferenceToggle @([int]$_) }) -join ' '")


def stl_prefs() -> str:
    """The user's STL options: quality, units, deviation, angle, components in one file."""
    return com("""$i = 78, 211 | % { Com $sw GetUserPreferenceIntegerValue @([int]$_) }
$d = 2, 3 | % { Com $sw GetUserPreferenceDoubleValue @([int]$_) }
($i + $d + (Com $sw GetUserPreferenceToggle @(72))) -join ' '""")


out = mcp.run_dir.resolve()
block = out / "files-block.SLDPRT"

# ---- Saving a part ------------------------------------------------------------
# 40 x 20 box, 10 deep along X (the Front Plane faces +X on this machine).
mcp.call("create_part")
mcp.call("sketch", shape="rectangle", width_mm=40, height_mm=20)
mcp.call("extrude_sketch", depth_mm=10)
assert "never saved" in active(), active()

r = mcp.call("save_document", expect_error=True)
assert "never been saved" in r.text, r.text
r = mcp.call("save_document", path="files-block.SLDPRT", expect_error=True)
assert "absolute" in r.text, r.text
r = mcp.call("save_document", path=str(out / "files-block.docx"), expect_error=True)
assert "format" in r.text, r.text
r = mcp.call("save_document", path=str(out / "no-such-folder" / "a.SLDPRT"), expect_error=True)
assert "no folder" in r.text, r.text
r = mcp.call("save_document", path=str(out / "files-block.SLDASM"), expect_error=True)
assert "doesn't hold a part" in r.text, r.text

r = mcp.call("save_document", path=str(block))
assert "saved as" in r.text and block.is_file(), r.text
assert str(block) in active() and "files-block" in active(), active()
r = mcp.call("save_document", path=str(block), expect_error=True)
assert "already exists" in r.text, r.text

# Change it and save in place.
before = block.stat().st_mtime_ns
mcp.call("set_dimension", name="D1@Boss-Extrude1", value_mm=15)
r = mcp.call("save_document")
assert "saved files-block" in r.text, r.text
assert block.stat().st_mtime_ns > before, "the file wasn't rewritten"

# ---- Exports and copies -------------------------------------------------------
for name, check in [("files-block.STEP", lambda b: b.startswith(b"ISO-10303-21")),
                    ("files-block.stl", lambda b: len(b) > 84),
                    ("files-block.x_t", lambda b: len(b) > 0),
                    ("files-block.IGS", lambda b: len(b) > 0)]:
    r = mcp.call("save_document", path=str(out / name))
    data = (out / name).read_bytes()
    assert "exported" in r.text and check(data), (r.text, data[:40])
    assert str(block) in active(), "an export changed the active document's file"
r = mcp.call("save_document", path=str(out / "files-block.STEP"), expect_error=True)
assert "already exists" in r.text, r.text
r = mcp.call("save_document", path=str(out / "files-block.STEP"), overwrite=True)
assert "exported" in r.text, r.text
r = mcp.call("save_document", path=str(out / "files-block.pdf"), expect_error=True)
assert "doesn't hold a part" in r.text, r.text

copy = out / "files-block-copy.SLDPRT"
r = mcp.call("save_document", path=str(copy), copy=True)
assert "copy" in r.text and copy.is_file(), r.text
assert str(block) in active(), active()

# ---- STL quality and units ------------------------------------------------------
mcp.call("create_part")
mcp.call("sketch", shape="circle", center=[0, 0], diameter_mm=50.8)
mcp.call("extrude_sketch", depth_mm=25.4)
prefs = stl_prefs()
stl = {}
for name, options in {
    "coarse": dict(stl_quality="coarse", stl_units="mm"),
    "fine": dict(stl_quality="fine", stl_units="mm"),
    "custom": dict(stl_deviation_mm=0.005, stl_angle_deg=2, stl_units="mm"),
    "cm": dict(stl_quality="fine", stl_units="cm"),
    "m": dict(stl_quality="fine", stl_units="m"),
    "in": dict(stl_quality="fine", stl_units="in"),
    "ft": dict(stl_quality="fine", stl_units="ft"),
}.items():
    path = out / f"files-stl-{name}.stl"
    mcp.call("save_document", path=str(path), **options)
    stl[name] = stl_info(path)
    assert stl_prefs() == prefs, f"{name}: the user's STL options changed"
assert stl["coarse"][0] < stl["fine"][0] < stl["custom"][0], stl
for name, mm in {"coarse": 1, "fine": 1, "custom": 1, "cm": 10, "m": 1000, "in": 25.4, "ft": 304.8}.items():
    # A coarse mesh's box is a little smaller than the cylinder's.
    for side, want in zip(stl[name][1], (25.4, 50.8, 50.8)):
        assert abs(side * mm - want) < 0.5, (name, stl[name])
r = mcp.call("save_document", path=str(out / "files-stl.STEP"), stl_units="mm", expect_error=True)
assert "STL" in r.text, r.text
r = mcp.call("save_document", path=str(out / "files-stl-huge.stl"), stl_deviation_mm=10, stl_angle_deg=10,
             expect_error=True)
assert "deviation" in r.text and stl_prefs() == prefs, r.text

# The user's own mesh options, a preset or a custom mesh, are put back after either kind of export.
# Com $sw with the block active: the deviation follows the active document.
quality, _, deviation, angle, _ = stl_prefs().split()
SET_PRESET = "Com $sw SetUserPreferenceIntegerValue @(78, %s) | Out-Null"
SET_CUSTOM = """Com $sw SetUserPreferenceDoubleValue @(2, [double]%s) | Out-Null
Com $sw SetUserPreferenceDoubleValue @(3, [double]%s) | Out-Null"""
try:
    for kind, code in {"1": SET_PRESET % 1, "2": SET_PRESET % 2, "3": SET_CUSTOM % (0.00002, 0.1)}.items():
        com(code)
        users = stl_prefs()
        assert users.split()[0] == kind, users
        for i, options in enumerate((dict(stl_quality="coarse"), dict(stl_quality="fine"),
                                     dict(stl_deviation_mm=0.005, stl_angle_deg=2))):
            mcp.call("save_document", path=str(out / f"files-stl-user{kind}-{i}.stl"), **options)
            assert stl_prefs() == users, f"{options}: the user's STL options {users} changed"
finally:
    # A hair less than it read, as StlDeviationToSet.
    com(SET_CUSTOM % (float(deviation) * (1 - 1e-9), angle) if quality == "3" else SET_PRESET % quality)
assert stl_prefs() == prefs, (stl_prefs(), prefs)

# The unit in the reply, with a warning when it's the user's and not mm.
units = prefs.split()[1]
try:
    com("Com $sw SetUserPreferenceIntegerValue @(211, 3) | Out-Null")
    r = mcp.call("save_document", path=str(out / "files-stl-unit.stl"))
    assert "in inches" in r.text and "give stl_units" in r.text, r.text
    r = mcp.call("save_document", path=str(out / "files-stl-unit-mm.stl"), stl_units="mm")
    assert r.text.endswith("coordinates in millimeters"), r.text
finally:
    com(f"Com $sw SetUserPreferenceIntegerValue @(211, {units}) | Out-Null")

# ---- 3MF: the STL mesh options, and its contents whatever the user's options -----
com("""$d = Com $sw ActiveDoc -Get
Com $d SetMaterialPropertyName2 @('', 'SOLIDWORKS Materials', 'Plain Carbon Steel') | Out-Null
$x = Com $d Extension -Get
Com $x SetMaterialPropertyValues @([double[]](1, 0, 0, 1, 1, .5, .3, 0, 0), 1, $null) | Out-Null""")
SET_3MF = "636, 637, 638 | %% { Com $sw SetUserPreferenceToggle @([int]$_, $%s) | Out-Null }"
users_3mf = threemf_prefs()
try:
    for user, name, options, color, material in [
            ("false", "coarse", dict(stl_quality="coarse", threemf_appearances=True), True, False),
            ("false", "fine", dict(stl_quality="fine", threemf_materials=True, threemf_decals=True), False, True),
            ("true", "custom", dict(stl_deviation_mm=0.005, stl_angle_deg=2, threemf_appearances=False,
                                    threemf_materials=False, threemf_decals=False), False, False),
            ("true", "default", {}, True, True)]:
        com(SET_3MF % user)
        before = threemf_prefs()
        path = out / f"files-3mf-{name}.3mf"
        r = mcp.call("save_document", path=str(path), **options)
        assert "as 3MF" in r.text and "coordinates" not in r.text, r.text
        model = model_3mf(path)
        assert 'unit="millimeter"' in model, model[:500]
        assert ("<m:color color=" in model, "Plain Carbon Steel" in model) == (color, material), (name, model[:900])
        if name in stl:
            assert abs(model.count("<triangle ") - stl[name][0]) <= 0.05 * stl[name][0], name
        assert (threemf_prefs(), stl_prefs()) == (before, prefs), f"{name}: the user's options changed"
finally:
    com("\n".join(f"Com $sw SetUserPreferenceToggle @({p}, ${on.lower()}) | Out-Null"
                  for p, on in zip((636, 637, 638), users_3mf.split())))
assert threemf_prefs() == users_3mf
r = mcp.call("save_document", path=str(out / "files-3mf-unit.3mf"), stl_units="mm", expect_error=True)
assert "always in mm" in r.text, r.text

# An assembly in one file, also when the user's option is a file per component.
mcp.call("save_document", path=str(out / "files-stl-cylinder.SLDPRT"))
mcp.call("create_assembly")
mcp.call("insert_components", file=str(out / "files-stl-cylinder.SLDPRT"),
         at=[{"origin_mm": [0, 0, 0]}, {"origin_mm": [100, 0, 0]}])
one_file = com("Com $sw GetUserPreferenceToggle @(72)")
try:
    com("Com $sw SetUserPreferenceToggle @(72, $false) | Out-Null")
    prefs = stl_prefs()
    existing = set(out.iterdir())
    path = out / "files-stl-assembly.stl"
    mcp.call("save_document", path=str(path), stl_quality="fine", stl_units="mm")
    assert stl_prefs() == prefs, "the user's STL options changed"
    written = {p.name.lower() for p in set(out.iterdir()) - existing if p.suffix.lower() == ".stl"}
    assert written == {path.name}, written
    count, sides = stl_info(path)
    assert count == 2 * stl["fine"][0] and sides[2] > 100, (count, sides)

    # A 3MF is one file with both components too, without that option.
    existing = set(out.iterdir())
    path = out / "files-3mf-assembly.3mf"
    mcp.call("save_document", path=str(path), stl_quality="fine")
    written = {p.name.lower() for p in set(out.iterdir()) - existing if p.suffix.lower() in (".stl", ".3mf")}
    assert written == {path.name}, written
    model = model_3mf(path)
    assert len(re.findall(r"<component [^>]*transform=", model)) == 2 and stl_prefs() == prefs, model[-900:]

    r = mcp.call("save_document", document="files-stl-cylinder.SLDPRT", path=str(out / "files-stl-other.stl"),
                 stl_deviation_mm=0.01, stl_angle_deg=5, expect_error=True)
    assert "active document" in r.text, r.text
finally:
    com(f"Com $sw SetUserPreferenceToggle @(72, ${one_file.lower()}) | Out-Null")
no_dialog_left()

# ---- Opening ------------------------------------------------------------------
close_all()
assert "no active document" in active(), active()
r = mcp.call("open_document", path=str(block))
assert "opened files-block" in r.text, r.text
assert x_extent() == 15, x_extent()

mcp.call("create_part")
assert "never saved" in active(), active()
r = mcp.call("open_document", path=str(block))
assert "already open" in r.text and str(block) in active(), (r.text, active())
assert x_extent() == 15, x_extent()

r = mcp.call("open_document", path=str(out / "nope.SLDPRT"), expect_error=True)
assert "no file" in r.text, r.text
# Importing its STEP would make a second files-block.SLDPRT (importing.py).
r = mcp.call("open_document", path=str(out / "files-block.STEP"), expect_error=True)
assert "a document called files-block.SLDPRT is open" in r.text, r.text

# Read-only: opens, but saving in place is refused.
r = mcp.call("open_document", path=str(copy), read_only=True)
assert "opened files-block-copy" in r.text, r.text
r = mcp.call("save_document", expect_error=True)
print("    read-only save:", r.text)
assert "read-only" in r.text, r.text

# ---- An assembly --------------------------------------------------------------
assembly = out / "files-pair.SLDASM"
mcp.call("open_document", path=str(block))
r = mcp.call("create_assembly")
assert r.text.startswith("created assembly "), r.text
assert "assembly" in active() and "never saved" in active(), active()
assert mcp.call("inspect_model", what="components").json.get("components", []) == [], "new assembly not empty"
assert not (open_dialogs := sw_dialogs()), open_dialogs
com(f"""$a = Com $sw ActiveDoc -Get
foreach ($o in 0.0, 0.06) {{
    if (-not (Com $a AddComponent5 @('{block}', 0, '', $false, '', 0.0, $o, $o))) {{ throw 'AddComponent5 failed' }}
}}""")
r = mcp.call("save_document", path=str(assembly))
assert "assembly" in r.text and assembly.is_file(), r.text
r = mcp.call("save_document", path=str(out / "files-pair.STEP"))
assert "exported" in r.text, r.text

close_all()
r = mcp.call("open_document", path=str(assembly))
assert "opened files-pair" in r.text and "assembly" in r.text, r.text
components = mcp.call("inspect_model", what="components").json["components"]
assert len(components) == 2, components

# ---- New drawings -------------------------------------------------------------
close_all()


def sheet():
    sheets = mcp.call("inspect_drawing").json["sheets"]
    assert len(sheets) == 1, sheets
    return sheets[0]


def unit_system():
    return int(com("Com (Com (Com $sw ActiveDoc -Get) Extension -Get) GetUserPreferenceInteger @(263, 0)"))


def doc_count():
    return int(com("Com $sw GetDocumentCount"))


# The stock template has no sheet of its own: A3 by default, no sheet format.
r = mcp.call("create_drawing")
assert r.text.startswith("created drawing ") and "A3 (420 x 297 mm), no sheet format" in r.text, r.text
assert "drawing" in active() and "never saved" in active(), active()
assert (sheet()["paper"], sheet()["size_mm"]) == ("A3", [420.0, 297.0]), sheet()
assert "MMGS" in r.text and unit_system() == 5, r.text

r = mcp.call("create_drawing", template="Drawing", sheet_format="a3 - iso", units="ips")
assert "A3 (420 x 297 mm), sheet format a3 - iso" in r.text and "units IPS" in r.text, r.text
assert sheet()["size_mm"] == [420.0, 297.0] and unit_system() == 3, sheet()
r = mcp.call("create_drawing", sheet_format="a3 - iso", paper_size="A4_portrait")
assert "A4 portrait (210 x 297 mm), sheet format a3 - iso" in r.text, r.text
r = mcp.call("create_drawing", paper_size_mm=[500, 300], units="cgs")
assert "500 x 300 mm" in r.text and "units CGS" in r.text, r.text
assert sheet()["size_mm"] == [500.0, 300.0] and unit_system() == 1, sheet()

# A template with a sheet of its own: NewDocument ignores the paper size
# asked for, so it's set up afterwards; without one the template's stays.
own_template = out / "files-a2-iso.drwdot"
com(f"""$d = Com $sw ActiveDoc -Get
if (-not (Com $d SetupSheet5 @([string]'Sheet1', [int]9, [int]12, 1.0, 1.0, $true, [string](Join-Path (Com $sw GetUserPreferenceStringValue @(7)) 'a2 - iso.slddrt'), [double]0, [double]0, 'Default', $true))) {{ throw 'SetupSheet5 failed' }}
if ((Com $d SaveAs3 @([string]'{own_template}', [int]0, [int]1)) -ne 0) {{ throw 'SaveAs3 failed' }}""")
r = mcp.call("create_drawing", template=str(own_template))
assert "A2 (594 x 420 mm), sheet format a2 - iso" in r.text and "first-angle" in r.text, r.text
r = mcp.call("create_drawing", template=str(own_template), paper_size="A1")
assert "A1 (841 x 594 mm), sheet format a2 - iso" in r.text, r.text
assert sheet()["size_mm"] == [841.0, 594.0], sheet()

# Refusals: unknown names list what there is; a template that makes another
# kind of document leaves nothing open.
before = doc_count()
r = mcp.call("create_drawing", template="no such template", expect_error=True)
assert "there are: " in r.text and "Drawing" in r.text, r.text
r = mcp.call("create_drawing", sheet_format="a3 - nope", expect_error=True)
assert "a3 - iso" in r.text, r.text
part_template = out / "files-part-as.drwdot"
part_template.write_bytes(Path(com("Com $sw GetUserPreferenceStringValue @(8)")).read_bytes())
r = mcp.call("create_drawing", template=str(part_template), expect_error=True)
assert "couldn't create a drawing" in r.text, r.text
r = mcp.call("create_drawing", paper_size="A3", paper_size_mm=[100, 100], expect_error=True)
assert doc_count() == before, f"{doc_count()} documents open, {before} before"
assert not (open_dialogs := sw_dialogs()), open_dialogs

# ---- A drawing ----------------------------------------------------------------
close_all()
drawing = out / "files-block.SLDDRW"
r = mcp.call("create_drawing", paper_size="A3")
com(f"""$d = Com $sw ActiveDoc -Get
if (-not (Com $d CreateDrawViewFromModelView3 @('{block}', '*Front', 0.1, 0.15, 0.0))) {{ throw 'Front view failed' }}""")
r = mcp.call("save_document", path=str(drawing))
assert "drawing" in r.text and drawing.is_file(), r.text
for name in ["files-block.pdf", "files-block.dxf"]:
    r = mcp.call("save_document", path=str(out / name))
    assert "exported" in r.text and "reported" not in r.text and (out / name).stat().st_size > 0, r.text
assert (out / "files-block.pdf").read_bytes().startswith(b"%PDF"), "not a PDF"
assert pdf_pages(out / "files-block.pdf") == 1
r = mcp.call("save_document", path=str(out / "files-drawing.STEP"), expect_error=True)
assert "doesn't hold a drawing" in r.text, r.text

# A drawing's PDF: every sheet by default, or the ones named (in the
# drawing's order, whatever order they're asked in); color for the export
# only. Details stays the active sheet.
mcp.call("add_sheet", name="Details", paper_size="A4")
mcp.call("add_sheet")
mcp.call("activate_sheet", sheet="Sheet1")
mcp.call("activate_sheet", sheet="Details")
color_before = com("Com $sw GetUserPreferenceToggle @(323)")
r = mcp.call("save_document", path=str(out / "files-all.pdf"))
assert "3 pages, one per sheet: Sheet1, Details, Sheet3" in r.text, r.text
assert pdf_pages(out / "files-all.pdf") == 3
r = mcp.call("save_document", path=str(out / "files-two.pdf"), pdf_sheets=["sheet3", "Sheet1"], pdf_color=False)
assert "2 pages, one per sheet: Sheet1, Sheet3; black and white" in r.text, r.text
assert pdf_pages(out / "files-two.pdf") == 2
assert com("Com $sw GetUserPreferenceToggle @(323)") == color_before, "PDF color option not put back"
r = mcp.call("save_document", path=str(out / "files-one.pdf"), pdf_sheets=["Details"], pdf_color=True)
assert "1 page, one per sheet: Details; in color" in r.text, r.text
assert pdf_pages(out / "files-one.pdf") == 1
active_sheets = [s["name"] for s in mcp.call("inspect_drawing").json["sheets"] if s.get("active")]
assert active_sheets == ["Details"], active_sheets
r = mcp.call("save_document", path=str(out / "files-none.pdf"), pdf_sheets=["Nope"], expect_error=True)
assert "no sheet \"Nope\"" in r.text and "Details" in r.text and not (out / "files-none.pdf").exists(), r.text
r = mcp.call("save_document", path=str(out / "files-sheets.dxf"), pdf_sheets=["Sheet1"], expect_error=True)
assert "for a PDF export" in r.text, r.text
# Untested before: a multi-sheet DXF -- one file, or one per sheet?
r = mcp.call("save_document", path=str(out / "files-sheets.dxf"))
print(f"    multi-sheet DXF: {r.text!r}; files: {sorted(p.name for p in out.glob('files-sheets*'))}")
assert not (open_dialogs := sw_dialogs()), open_dialogs

close_all()
r = mcp.call("open_document", path=str(drawing))
assert "opened files-block" in r.text and "drawing" in r.text, r.text
assert mcp.call("inspect_drawing").json, "inspect_drawing on the opened drawing"

# ---- Missing references ---------------------------------------------------------
# The assembly's part renamed away: SolidWorks must not ask where it went.
close_all()
moved = out / "files-block-moved.SLDPRT"
block.rename(moved)
try:
    r = mcp.call("open_document", path=str(assembly))
    assert "opened files-pair" in r.text and "suppressed" in r.text, r.text
    components = mcp.call("inspect_model", what="components").json["components"]
    assert [c.get("state") for c in components] == ["suppressed"] * 2, components
    assert not (open_dialogs := sw_dialogs()), open_dialogs
finally:
    close_all()
    moved.rename(block)

assert not (open_dialogs := sw_dialogs()), open_dialogs
