# The GRF archive

Gravity calls it GPak internally: `CPakMgr` owns a list of `CGPak`, each backed
by a `CMemMapPakFile` file mapping. The client's own strings are the fastest way
back to it — `CGPak::Open` compares the magic against **"Master of Magic"**, and
that literal is the anchor to re-locate everything else in a different build.

Reference implementation: [`src/grf/grf_archive.cpp`](../../src/grf/grf_archive.cpp).
Reconstructed types and the annotation table: [`ida/grf_archive_types.h`](../../ida/grf_archive_types.h),
[`ida/grf_archive_symbols.json`](../../ida/grf_archive_symbols.json).

## Header — 46 bytes, packed

```c
char magic[15];        // "Master of Magic" or "Event Horizon"
u8   key[15];          // unused by every shipping archive
u32  tableOffset;
u32  seed;
u32  fileCountPlus7;
u32  version;
```

Two things are decided here and both are easy to get wrong:

**The magic picks the offset width.** `"Master of Magic"` means 32-bit data
offsets and `fileCount = fileCountPlus7 - seed - 7`. `"Event Horizon"` means
64-bit offsets, `fileCount = fileCountPlus7` verbatim, and — the part that is
not guessable — the **high dword of the table offset is taken from `seed`**,
the field that in the 32-bit variant is part of the count arithmetic.

**All data offsets are relative to the end of the header**, so 46 is added once
at parse time and stored offsets become absolute.

## File table — `version & 0xFF00`

| value | table | record |
| --- | --- | --- |
| `0x100` | stored verbatim, running to the end of the file | name is itself obfuscated |
| `0x200` | zlib, behind `{u32 compressedSize, u32 realSize}` | `name\0` + 17 fixed bytes, 32-bit offset |
| `0x300` | zlib, behind `{u32 extra, u32 compressedSize, u32 realSize}` | `name\0` + 21 fixed bytes, 64-bit offset |

The 0x300 header has **three** dwords, not two, and the extra one comes first.
Reading it as a 0x200 header inflates garbage.

The v2 record is 17 bytes and the v3 record 21, laid out with a field order
worth stating explicitly because it is not the obvious one — **the compressed
size is the second dword on disk but the first field in the record**:

```c
struct GPakDiskEntryV2 {           struct GPakDiskEntryV3 {
  u32 sizeCompressed;                u32 sizeCompressed;
  u32 sizeAligned;                   u32 sizeAligned;
  u32 sizeReal;                      u32 sizeReal;
  u8  flags;                         u8  flags;
  u32 offset;                        u32 offsetLo;
};                                   u32 offsetHi;
                                   };
```

`sizeAligned` is what is actually stored on disk and what you read;
`sizeCompressed` is what the codec was told; `sizeReal` is the inflated size and
the value to validate against.

No official archive still ships the 0x1xx format, and its per-record names carry
their own obfuscation, so the reader reports it rather than guessing.

In memory the client normalises all of this into a 0x120-byte `GPakEntry` with
both offset halves, a `nameHash` and a 256-byte name, held in a `std::vector`
(`GPakEntryVec`).

## Entry flags

```c
GPAK_FLAG_COMPRESSED = 0x01
GPAK_FLAG_DES_MIXED  = 0x02
GPAK_FLAG_DES_HEADER = 0x04
GPAK_FLAG_GPAKEX     = 0x80
```

Order matters when reading: the cipher is applied **over the stored bytes,
underneath the compression**, so decrypt first, then inflate. `0x80` (GPakEx)
uses a separate 196-byte cipher state held in `CGPak` and is reported as
unsupported.

An entry with no flags and `sizeReal == 0` is a directory placeholder, not a
file.

## The content cipher, and why it is not really DES

This is the good part. The client carries a **complete, correct DES**: IP, FP,
PC-1, PC-2, the E and P permutations, and all eight S-boxes. `CGPak::ReadFileData`
even derives a per-entry key from the filename — `'n'` + the first six
characters of the basename + `'k'` — and hands it to `GPakDes::SetKey`.

And then `GPakDes::BuildKeySchedule` **masks both PC-1 halves to zero**. Every
subkey is zero, including subkey 15, which is the only one a single decrypt
round uses. The derived key never reaches the cipher. What is left is one
Feistel round with an all-zero round key — a fixed, keyless byte permutation
that happens to be spelled with DES tables.

So [`grf_des.cpp`](../../src/grf/grf_des.cpp) carries the stock DES tables and no
key schedule at all. The round is exactly one Feistel step; the preoutput is
`(L ^ f(R)) || R`, halves in DES's usual swapped order, matching `CGPak`'s call
in `GPakDes::DecodeHeaderOnly`.

Two modes:

- **`0x04`, header-only** — the first 20 blocks are DES-decrypted, the rest is
  plaintext.
- **`0x02`, mixed** — the first 20 blocks *plus* every `cycle`-th block are
  DES-decrypted, and every 8th of the remaining blocks goes through a separate
  byte shuffle. `cycle` is derived from the **decimal digit count** of the
  entry's compressed size, which is as odd as it sounds and is why the mode
  cannot be applied without knowing that size.

### The flag lies sometimes

Verified against `event.grf`: 30 of its 31 entries inflate to exactly their
recorded size. The one that does not, `data\Thumbs.db`, is flagged `0x04` but
its payload is actually mixed-mode. The retail client has no fallback and
simply fails on it.

The reader here re-reads the stored bytes and retries with the other mode when
the flagged one fails to inflate. The re-read (rather than keeping a spare copy)
is deliberate — `decode_entry` works in place, and holding a second buffer for
every encrypted entry to rescue one file is the wrong trade.

## Names

Archive-native names are CP949 bytes with `\` separators, not necessarily
NUL-terminated when they fill the field. Everything that consumes a path —
`read_entry`, RSW model references, RSM texture names — wants those original
bytes; only the UI wants UTF-16. Lookups fold case and treat `/` and `\` alike,
because models reference their textures with either separator.

## Client-side entry points

| symbol | address | what it does |
| --- | --- | --- |
| `CPakMgr::AddPak` | `0xA823E0` | allocates `CGPak` (0x118) + `CMemMapPakFile` (0x40), opens the mapping, pushes onto the list, calls `CGPak::Open` on the **front** node |
| `CPakMgr::GetFileData` | `0xA82600` | `(name, &size, bDiskOnly)`; honours `g_bReadFromDiskFirst`. Buffer is `VirtualAlloc(sizeReal + 8)`, caller `VirtualFree`s |
| `CPakMgr::IsFileExist` | `0xA829F0` | walks the pak list via `CGPak::FindEntry`, falls back to `FindFirstFileA` |

Addresses are for imagebase `0x400000` in module md5
`b536688c0f06f385b715b37b5c667b99`. See [`ida/README.md`](../../ida/README.md)
for re-applying them.
