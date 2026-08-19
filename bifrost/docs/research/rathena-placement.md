# Where things actually stand — rAthena as a placement source

The client archive knows what every NPC and monster *looks like* and what it is
called. It never says where any of them stands. That lives in the server's
scripts.

For an offline world explorer they can simply be read off disk — no server, no
networking, no protocol. Reader:
[`src/world/rathena.cpp`](../../src/world/rathena.cpp).

## The line format

Tab-separated, under `npc/**/*.txt`:

```
prontera,101,288,3	script	Shuger#pront	98,{
airplane,243,29,0	duplicate(#AirshipWarp-1)	#AirshipWarp-2	45,1,1
prt_fild00,0,0	monster	Roda Frog	1012,169,5000
```

So `map,x,y,facing`, a tab, then the kind. Two traps, and both **silently match
nothing** rather than failing loudly:

1. **Monster lines carry only `map,x,y`** — three fields, not four.
2. **`duplicate` is followed by `(`**, not a tab.

## Counts

Across all scripts: 9,171 `script`, 11,481 `duplicate`, 339 `shop` — about
**20,991 NPCs** — plus **4,338 warps** and **8,192 monster spawns**. Prontera
alone has 315 NPCs (185 + 84 + 46), 24 warps and 1 monster spawn.

**Monsters are mostly not placed.** 6,274 of the 8,192 spawn entries sit at
`0,0`, which means "roam the whole map". They need spawn logic, not positions.
NPCs are genuinely fixed, which is what makes them worth drawing.

## The coordinate mapping

Verified across prontera, geffen, yuno and payon: **GAT is exactly 2× GND on
both axes**, and GND's `zoom` is 10.0, so one GAT cell is **5.0 world units**.

```
world = (x * 5.0, height sampled from the GND, y * 5.0)
```

then the usual Y handling. Facing is 0–7.

`rathena::kUnitsPerCell = 5.0f` is that constant.

## Resolving a sprite

The trailing number on a script line (e.g. `98`) is an npcidentity id, and the
chain is:

```
id -> npcidentity.lub -> constant -> jobname.lub -> sprite name
   -> data\sprite\npc\<name lowercased>.spr + .act
```

Every link is inside the GRF. Player races live under `data\sprite\인간족\` and
monsters under `data\sprite\몬스터\`.

### Most ids are numeric, and the named ones are meant to be invisible

5,457 of 9,170 script lines carry a numeric job id rather than a name. The named
ones are mostly deliberately invisible helpers — `HIDDEN_WARP_NPC` (420),
`CLEAR_NPC` (243), `WARPNPC` (181), `HIDDEN_NPC` (161) — as are id `-1` (581
uses), 111, 139 and 45. **Those correctly have no sprite and must not be counted
as resolution failures**, which is why `Placement::sprite_id == -1` means
"deliberately invisible" here rather than "unknown".

### The id → name table cannot come from the client directly

`npcidentity.lub` and `jobname.lub` are **Lua 5.1 bytecode** (`\x1BLuaQ`), and
the `.lua` text entries in the GRF are empty placeholders. Two ways round it:

- **Bootstrap.** OpenMidgard's `JobNameTable.generated.inc` is a plain
  `{ id, "NAME" }` table — 1,644 entries, ids 0–25018. Measured against this
  `data.grf`: **425 of 612 distinct visible ids resolve to a real `.spr`,
  covering 3,116 placements**, roughly 80% of genuinely visible NPCs. The 177
  misses are modern ids absent from that 2008-era table. This is what
  `src/world/job_names.inc` carries.
- **Proper.** Read the modern `jobname.lub` with a Lua 5.1 undump.
  OpenMidgard's `lua51_lundump_compat.c` is a working reference. This keeps the
  modern executable as the baseline and should reach full coverage.

## What blocks the rest

None of this draws anything until SPR/ACT billboard actors exist — which is the
same subsystem monsters and players need anyway. Build that first; rAthena
placement is then data plumbing.
