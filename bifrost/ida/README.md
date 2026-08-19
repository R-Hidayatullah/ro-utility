# IDA artefacts

Everything here describes **`Ragexe.exe`**, md5 `b536688c0f06f385b715b37b5c667b99`,
imagebase `0x400000`, as shipped in the Steam install at
`C:\Program Files (x86)\Steam\steamapps\common\Ragnarok\`.

The `.idb`/`.i64` databases themselves are not tracked — they are tens to
hundreds of megabytes and contain the binary. What is tracked is everything
needed to rebuild the useful parts of one: the reconstructed types, the symbol
and comment table, and a script that re-applies both.

## Files

| file | what it is |
| --- | --- |
| `grf_archive_types.h` | the GRF/GPak subsystem — `CGPak`, `CPakMgr`, the on-disk header and the v2/v3 records, entry flags |
| `grf_archive_symbols.json` | function names, prototypes and comments for that subsystem, keyed by absolute address |
| `grf_archive_apply.py` | re-applies both to a fresh IDB |
| `map_types.h` | `.gat` / `.gnd` / `.rsw`, with the loader addresses for each |
| `str_effect_types.h` | `.str` effect animations and the 124-byte keyframe |
| `granny_2105_types.h` | Granny 2.1.0.5 runtime structs and their deltas from the modern SDK |
| `mcp.example.json` | MCP wiring, see below |

Each header is written to be read on its own — the comment at the top of each
carries the loader addresses, the version gates and how the layout was
confirmed. The prose versions are in [`../docs/research/`](../docs/research).

## Re-applying the annotations

```
IDA -> File > Script file... -> grf_archive_apply.py
```

The md5 check is a **warning, not a hard stop**. If you are porting to another
client build, re-locate `CGPak::Open` by the `"Master of Magic"` string and
rebase the table — that literal is the most stable anchor in the subsystem, and
everything else in `grf_archive_symbols.json` hangs off functions reachable from
it.

## Driving IDA from an agent

The research in `docs/research/` was done through
[ida-pro-mcp](https://github.com/mrexodia/ida-pro-mcp), which exposes the open
database over HTTP so decompilation, type application and cross-references can
be driven programmatically. Copy `mcp.example.json` to `.mcp.json` at the
repository root (it is gitignored) and start the plugin inside IDA:

```json
{
  "mcpServers": {
    "ida-pro-mcp": {
      "type": "http",
      "url": "http://127.0.0.1:13337/mcp"
    }
  }
}
```

The server binds to the **currently open database**, so open `Ragexe.exe.i64`
first. `server_health` reports which one it is holding, along with whether
auto-analysis and Hex-Rays are ready — worth checking before trusting a
decompile, since a database still analysing will happily return a partial
function.

## Working method

What made the difference on this binary was not decompiling harder. It was
pairing every hypothesis with a corpus scan:

1. Find the loader (usually via a magic string or an error message —
   `"Master of Magic"`, `"LoadAniClip: Version is incorrect"`).
2. Read what it does field by field, honouring every version gate.
3. Write a reader that mirrors it.
4. Run that reader over **every file of the format** in `data.grf` and require
   it to land exactly on the last byte of each.

Step 4 is where the actual findings came from. A version gate off by one minor,
a record stride short by four bytes, a field read in the wrong order — none of
those are visible in a spot check and all of them are obvious when 1,011 of
1,012 files end cleanly and one does not. `bifrost_format` links without any
Win32 or D3D dependency specifically so step 4 is cheap; see
[`../docs/research/rsm-models.md`](../docs/research/rsm-models.md#testing-against-the-corpus)
for the exact command line.
