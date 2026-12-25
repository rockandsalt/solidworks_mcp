# SolidWorks MCP

[![SolidWorks MCP on Glama](https://glama.ai/mcp/servers/rockandsalt/solidworks_mcp/badges/score.svg)](https://glama.ai/mcp/servers/rockandsalt/solidworks_mcp)

An [MCP](https://modelcontextprotocol.io) server that lets AI assistants such as
Claude and Codex model in SOLIDWORKS: sketch, build and edit features,
assemble components, make drawings, and inspect the result.

https://github.com/user-attachments/assets/2af9d51d-89a5-4be4-aa0d-1814073a9147

```
MCP client ──stdio──▶ mcp_server.exe ──gRPC (localhost)──▶ sld_mcp.dll (SOLIDWORKS add-in) ──COM──▶ SOLIDWORKS
```

## Requirements

- Windows 10/11, 64-bit
- SOLIDWORKS 2025 or newer

## Install

1. Download `sld_mcp-setup-<version>.exe` from
   [Releases](../../releases) and run it.
2. In the installer, tick **Claude Desktop** and/or **Codex** to register the
   server with them.
3. Start SOLIDWORKS. The add-in loads at startup.

**Installed the server from an MCP registry or a `.mcpb` bundle?** That is
only the MCP server; it still needs the SOLIDWORKS add-in. Run the setup
`.exe` from [Releases](../../releases) once (leave the Claude Desktop / Codex
boxes unticked, so the client doesn't get a second copy of the server), then
restart SOLIDWORKS.

For other MCP clients, point them at `C:\Program Files\SolidWorks MCP\mcp_server.exe`
(stdio, no arguments). For example, with Claude Code:

```
claude mcp add solidworks "C:\Program Files\SolidWorks MCP\mcp_server.exe"
```

Clients with tool search (Claude Code defers MCP tools by default) only load
the tools a task needs. For a client without it, list fewer tools (a smaller
prompt) by starting the server on a subset:
`--modes modeling,assembly,drawing` (any of the three) and/or `--inspect-only`
(tools that change nothing). For example, a drawings-only server:

```
claude mcp add solidworks-drawing -- "C:\Program Files\SolidWorks MCP\mcp_server.exe" --modes drawing
```

## What it can do

- **Documents**: new parts, assemblies and drawings; open, save, export, import
  STEP / IGES / Parasolid; units; undo.
- **Sketches**: lines, arcs, circles, splines, slots, polygons, ellipses, text;
  trim, extend, offset, mirror, pattern; dimensions and relations.
- **Features**: extrude, revolve, sweep, loft (boss and cut), Hole Wizard, modeled threads,
  fillet, chamfer, shell, rib, draft, mirror and patterns; combine, split,
  move and copy bodies; edit, reorder,
  suppress, roll back or delete them.
- **Reference geometry**: planes, axes, points, coordinate systems.
- **Assemblies**: insert, replace, fix and move components; mates and their
  limits; mobility and interference checks.
- **Configurations, equations and design tables.**
- **Drawings**: sheets, standard, projected, section, detail and auxiliary
  views; dimensions, model items, notes, tables, balloons, title blocks.
- **Annotations**: GD&T (feature control frames, datums), surface finish and
  weld symbols, center marks and centerlines.
- **Inspection**: feature tree, sketches, mass properties, measurements,
  rebuild diagnostics, feature recognition on imported bodies, and rendered
  images of models and drawing sheets.
- **`run_macro`**: runs VBA inside SOLIDWORKS for anything the other tools
  don't cover.

## Why this server

Most other SolidWorks MCP servers are a Python or Node.js process that drives
SolidWorks from outside over COM, and some write VBA macros for calls they
can't make directly. This one differs in four ways:

- **It runs inside SolidWorks:** a COM call takes 1.6 µs in process against 7.5 ms from another process.
- **It reports failures:** each tool deletes the empty or bad features SolidWorks makes silently, says why, and never stops on a modal dialog.
- **It covers the whole workflow:** 110 tools, from parts and assemblies to full drawings with GD&T, plus rendered images so the AI sees its work.
- **It installs in one step:** one setup `.exe` installs everything, with no Python, Node.js or build step.

## Build from source

Needs Visual Studio 2026 with C++ (x64), vcpkg, Rust, and SOLIDWORKS
installed. For the installer you also need NSIS.

```powershell
.\build.ps1                      # add-in (Debug) + server
.\build.ps1 -Target register     # register the add-in (admin, once)
.\build.ps1 -Target installer    # Release builds + setup .exe, .mcpb, server.json in installer\out
.\build.ps1 -Target test         # C++ tests, no SOLIDWORKS needed
```

SOLIDWORKS locks the add-in DLL, so close it before rebuilding the add-in and
restart it to load the new build.

To release to the [MCP Registry](https://registry.modelcontextprotocol.io):
upload `sld_mcp-setup-<version>.exe` and `solidworks-mcp-<version>.mcpb` to
the GitHub release tagged `<version>` (the registry entry points at that URL),
then, from `installer\out`, run `mcp-publisher login github` and
`mcp-publisher publish` (it reads `server.json` there). `server.json` holds the
bundle's SHA-256, so upload and publish from the same build: rebuilding
means uploading again. The bundle and entry
come from `installer\mcpb\`; Node.js (`npx`) is needed to pack the bundle.

The Rust code is kept `cargo fmt`-clean (CI checks it). To have commits
refused when it isn't, enable the repo's hooks once per clone:
`git config core.hooksPath .githooks`.

## Feedback

Built something with it? Share it in
[Show and tell](https://github.com/rockandsalt/solidworks_mcp/discussions/categories/show-and-tell).
Something broke? [Open an issue](../../issues).

## License

[AGPL-3.0](LICENSE)
