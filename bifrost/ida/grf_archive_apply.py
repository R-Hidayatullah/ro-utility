"""
Re-apply the GRF/GPak archive-subsystem annotations to a fresh Ragexe.exe IDB.

  IDA -> File > Script file... -> grf_archive_apply.py

Addresses are absolute for imagebase 0x400000 and are only valid for the exact
module below. The md5 check is a warning, not a hard stop -- if you are porting
to another client build, re-locate CGPak::Open by the "Master of Magic" string
and rebase the table.
"""
import idc, idaapi, ida_name, ida_funcs, ida_nalt, ida_typeinf

EXPECT_MD5 = 'b536688c0f06f385b715b37b5c667b99'

TYPES = r"""

/* 259 */
struct GPakEntry
{
  unsigned int sizeAligned;
  unsigned int sizeCompressed;
  unsigned int sizeReal;
  unsigned int reserved0C;
  unsigned int offsetLo;
  unsigned int offsetHi;
  unsigned __int8 flags;
  unsigned __int8 pad19[3];
  unsigned int nameHash;
  char name[256];
};

/* 260 */
struct GPakEntryKey
{
  unsigned int nameHash;
  char name[256];
};

/* 261 */
struct GPakEntryVec
{
  struct GPakEntry *begin;
  struct GPakEntry *end;
  struct GPakEntry *cap;
};

/* 262 */
struct GPakByteVec
{
  unsigned __int8 *begin;
  unsigned __int8 *end;
  unsigned __int8 *cap;
};

/* 266 */
#pragma pack(push, 1)
struct GPakHeader
{
  char magic[15];
  unsigned __int8 key[15];
  unsigned int tableOffset;
  unsigned int seed;
  unsigned int fileCountPlus7;
  unsigned int version;
};
#pragma pack(pop)

/* 267 */
#pragma pack(push, 1)
struct GPakDiskEntryV2
{
  unsigned int sizeCompressed;
  unsigned int sizeAligned;
  unsigned int sizeReal;
  unsigned __int8 flags;
  unsigned int offset;
};
#pragma pack(pop)

/* 268 */
#pragma pack(push, 1)
struct GPakDiskEntryV3
{
  unsigned int sizeCompressed;
  unsigned int sizeAligned;
  unsigned int sizeReal;
  unsigned __int8 flags;
  unsigned int offsetLo;
  unsigned int offsetHi;
};
#pragma pack(pop)

/* 263 */
struct CPakFile
{
  void *vftable;
};

/* 264 */
struct CMemMapPakFile
{
  void *vftable;
  void *hFile;
  void *hMapping;
  int field_0C;
  unsigned int maxViewSize;
  int field_14;
  unsigned int fileSizeLo;
  unsigned int fileSizeHi;
  unsigned int viewOffsetLo;
  unsigned int viewOffsetHi;
  unsigned int allocGranularityMask;
  int field_2C;
  void *pView;
  struct GPakByteVec scratch;
};

/* 265 */
struct CGPak
{
  void *vftable;
  int field_04;
  struct CPakFile *pPakFile;
  unsigned int version;
  unsigned int fileCount;
  int field_14;
  unsigned int tableOffsetLo;
  unsigned int tableOffsetHi;
  unsigned int tableSize;
  struct GPakEntryVec entries;
  struct GPakByteVec scratch;
  unsigned __int8 cs[24];
  unsigned __int8 gpakExCipher[196];
};

/* 269 */
enum GPakEntryFlags
{
  GPAK_FLAG_COMPRESSED = 0x1,
  GPAK_FLAG_DES_MIXED = 0x2,
  GPAK_FLAG_DES_HEADER = 0x4,
  GPAK_FLAG_GPAKEX = 0x80,
};


"""

SYMBOLS = [
    {
        "ea": "0xA823E0",
        "kind": "func",
        "name": "CPakMgr::AddPak",
        "proto": "bool __thiscall AddPak(void *this, LPCSTR lpFileName);",
        "cmt": "CPakMgr::AddPak - allocates CGPak (0x118) + CMemMapPakFile (0x40), opens the file mapping, pushes {CPakFile*, CGPak*} onto the std::list at this, then calls CGPak::Open on the FRONT node."
    },
    {
        "ea": "0xA82600",
        "kind": "func",
        "name": "CPakMgr::GetFileData",
        "proto": "void *__thiscall GetFileData(void *this, LPCSTR lpFileName, unsigned int *pOutSize, char bDiskOnly);",
        "cmt": "CPakMgr::GetFileData(name, &size, bDiskOnly)\nbDiskOnly -> read straight from disk. Otherwise, if g_bReadFromDiskFirst, try disk then walk the pak list;\nelse walk the pak list first and fall back to disk. Buffer is VirtualAlloc(sizeReal + 8); caller frees with VirtualFree."
    },
    {
        "ea": "0xA829F0",
        "kind": "func",
        "name": "CPakMgr::IsFileExist",
        "proto": "bool __thiscall IsFileExist(void *this, LPCSTR lpFileName, char bDiskOnly);",
        "cmt": "CPakMgr::IsFileExist - walks the pak list calling CGPak::FindEntry, falls back to FindFirstFileA."
    },
    {
        "ea": "0xA822A0",
        "kind": "func",
        "name": "CGPak::VectorDeletingDtor",
        "proto": "char *__thiscall VectorDeletingDtor(char *Block, char);",
        "cmt": ""
    },
    {
        "ea": "0xA86DD0",
        "kind": "func",
        "name": "CGPak::Reset",
        "proto": "void __thiscall Reset(CGPak *this);",
        "cmt": ""
    },
    {
        "ea": "0xA86F80",
        "kind": "func",
        "name": "CGPak::Open",
        "proto": "bool __thiscall Open(CGPak *this, CPakFile *pPakFile);",
        "cmt": "CGPak::Open(CPakFile*)\nMaps the first 46 bytes (GPakHeader) and validates the magic:\n  'Master of Magic' -> fileCount = hdr.fileCountPlus7 - hdr.seed - 7, tableOffsetHi = 0\n  'Event Horizon'   -> fileCount = hdr.fileCountPlus7, tableOffsetHi = hdr.seed (64-bit paks)\ntableOffset = hdr.tableOffset + 46. Dispatches on (version & 0xFF00):\n  0x100 -> ReadFileTable_v1xx (plain table, one DES-named record per file)\n  0x200 -> ReadFileTable_v2xx (zlib table, 8-byte hdr, 17-byte records, 32-bit offset)\n  0x300 -> ReadFileTable_v3xx (zlib table, 12-byte hdr, 21-byte records, 64-bit offset)\nAnything else -> Reset() and fail."
    },
    {
        "ea": "0xA870B0",
        "kind": "func",
        "name": "CGPak::ReadFileTable_v1xx",
        "proto": "bool __thiscall ReadFileTable_v1xx(CGPak *this);",
        "cmt": "CGPak::ReadFileTable_v1xx - uncompressed file table. Names are DES-scrambled; '.gnd' entries get special handling."
    },
    {
        "ea": "0xA87490",
        "kind": "func",
        "name": "CGPak::ReadFileTable_v2xx",
        "proto": "bool __thiscall ReadFileTable_v2xx(CGPak *this);",
        "cmt": "CGPak::ReadFileTable_v2xx - zlib file table.\nHeader at tableOffset: {u32 sizeCompressed, u32 sizeReal}. Inflate, then walk records:\n  char name[]; '\\0'; GPakDiskEntryV2 (17 bytes, 32-bit offset). offsetHi forced to 0."
    },
    {
        "ea": "0xA87660",
        "kind": "func",
        "name": "CGPak::ReadFileTable_v3xx",
        "proto": "bool __thiscall ReadFileTable_v3xx(CGPak *this);",
        "cmt": "CGPak::ReadFileTable_v3xx - zlib file table with 64-bit offsets.\nHeader at tableOffset: {u32 sizeCompressed, u32 sizeReal, u32 extra}. Inflate, then walk records:\n  char name[]; '\\0'; GPakDiskEntryV3 (21 bytes, 64-bit offset)."
    },
    {
        "ea": "0xA86C90",
        "kind": "func",
        "name": "CGPak::ReadRawFileTable",
        "proto": "void __thiscall ReadRawFileTable(CGPak *this, GPakByteVec *pOutTable, __int64 *pOutInfo);",
        "cmt": "CGPak::ReadRawFileTable - re-reads the raw (still compressed) file table into a byte vector; used by the GPakEx layer to derive pak-level cipher info."
    },
    {
        "ea": "0xA86BE0",
        "kind": "func",
        "name": "CGPak::FindEntry",
        "proto": "bool __thiscall FindEntry(CGPak *this, GPakEntryKey *key, GPakEntry *pOut);",
        "cmt": "CGPak::FindEntry - std::lower_bound over the sorted entry array (stride 0x120) using GPakEntry::KeyLess (hash, then strcmp). Copies the whole 0x120 entry into pOut on hit."
    },
    {
        "ea": "0xA868A0",
        "kind": "func",
        "name": "CGPak::ReadFileData",
        "proto": "bool __thiscall ReadFileData(CGPak *this, GPakEntry *pEntry, void *pDst);",
        "cmt": "CGPak::ReadFileData(GPakEntry*, void *pDst)\nMaps sizeAligned bytes at (offset + 46) from the backing CPakFile, then:\n  flags & 0x80 -> GPakEx::DecryptEntry (modern encrypted paks; key derived from full name)\n  flags & 0x02 -> GPakDes::DecodeMixed   (DES + byte shuffle, cycle from digit count of sizeCompressed)\n  flags & 0x04 -> GPakDes::DecodeHeaderOnly (first 20 blocks only)\n  else         -> raw\nThen flags & 0x01 -> zlib_uncompress into pDst, else memcpy sizeReal bytes.\nLegacy DES key = last 6 chars of the basename, padded, wrapped by 'n'...'k'.\nSerialised on the per-CGPak CRITICAL_SECTION at +0x3C."
    },
    {
        "ea": "0xA864E0",
        "kind": "func",
        "name": "CGPak::SortEntries",
        "proto": "void __cdecl SortEntries(GPakEntry *begin, GPakEntry *end, int count, int depth);",
        "cmt": ""
    },
    {
        "ea": "0xA88080",
        "kind": "func",
        "name": "GPakEntry::SetName",
        "proto": "GPakEntryKey *__thiscall SetName(GPakEntryKey *this, const char *name);",
        "cmt": "GPakEntry::SetName - copies name to key->name, lowercases it, then djb2 hash (h = 5381; h = c + 33*h) into key->nameHash."
    },
    {
        "ea": "0xA87ED0",
        "kind": "func",
        "name": "GPakEntryKey::InitFromName",
        "proto": "GPakEntryKey *__thiscall InitFromName(GPakEntryKey *this, const char *name);",
        "cmt": ""
    },
    {
        "ea": "0xA87EF0",
        "kind": "func",
        "name": "GPakEntryKey::InitFromGlobalName",
        "proto": "char *__thiscall InitFromGlobalName(char *this);",
        "cmt": ""
    },
    {
        "ea": "0xA87FD0",
        "kind": "func",
        "name": "GPakEntry::KeyLess",
        "proto": "bool __thiscall KeyLess(GPakEntryKey *this, GPakEntryKey *rhs);",
        "cmt": "GPakEntry::KeyLess - sort/search predicate: compare nameHash first, fall back to strcmp on the lowercased name."
    },
    {
        "ea": "0xA87F70",
        "kind": "func",
        "name": "GPakEntry::KeyNotEqual",
        "proto": "bool __thiscall KeyNotEqual(GPakEntryKey *this, GPakEntryKey *rhs);",
        "cmt": ""
    },
    {
        "ea": "0xA87AA0",
        "kind": "func",
        "name": "GPakEntryVec::CopyRange",
        "proto": "char *__stdcall CopyRange(char *, char *, int);",
        "cmt": ""
    },
    {
        "ea": "0xA87A60",
        "kind": "func",
        "name": "GPakEntryVec::AppendDefault",
        "proto": "int __stdcall AppendDefault(void *, int, int);",
        "cmt": ""
    },
    {
        "ea": "0xA87E40",
        "kind": "func",
        "name": "GPakEntryVec::Resize",
        "proto": "GPakEntry *__thiscall Resize(GPakEntryVec *this, unsigned int newCount);",
        "cmt": ""
    },
    {
        "ea": "0xA862F0",
        "kind": "func",
        "name": "GPakEntryVec::Grow",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xA81FF0",
        "kind": "func",
        "name": "GPakEntryVec::Free",
        "proto": "int __thiscall Free(_DWORD);",
        "cmt": ""
    },
    {
        "ea": "0xA867A0",
        "kind": "func",
        "name": "GPakAlignedBuf::Alloc32",
        "proto": "void *__thiscall Alloc32(GPakByteVec *this, size_t size);",
        "cmt": ""
    },
    {
        "ea": "0x649E60",
        "kind": "func",
        "name": "GPakByteVec::Resize",
        "proto": "unsigned __int8 *__thiscall Resize(GPakByteVec *this, unsigned int newSize);",
        "cmt": ""
    },
    {
        "ea": "0xA823B0",
        "kind": "func",
        "name": "CPakFile::VectorDeletingDtor",
        "proto": "_DWORD *__thiscall VectorDeletingDtor(_DWORD *Block, char);",
        "cmt": ""
    },
    {
        "ea": "0xA82330",
        "kind": "func",
        "name": "CMemMapPakFile::VectorDeletingDtor",
        "proto": "char *__thiscall VectorDeletingDtor(char *Block, char);",
        "cmt": ""
    },
    {
        "ea": "0xA82D30",
        "kind": "func",
        "name": "CMemMapPakFile::GetSize",
        "proto": "__int64 __thiscall GetSize(CMemMapPakFile *this);",
        "cmt": "CMemMapPakFile::GetSize - returns the 64-bit file size at +0x18. (IDA had mis-applied a CRT library name here.)"
    },
    {
        "ea": "0xA87C90",
        "kind": "func",
        "name": "CMemMapPakFile::MapView",
        "proto": "void *__thiscall MapView(CMemMapPakFile *this, unsigned int offsetLo, unsigned int offsetHi, unsigned int size);",
        "cmt": "CMemMapPakFile::MapView - MapViewOfFile with 64-bit offset, snapped down to dwAllocationGranularity; reuses the current view when the request falls inside it."
    },
    {
        "ea": "0xA87B80",
        "kind": "func",
        "name": "CMemMapPakFile::Init",
        "proto": "void __thiscall Init(CMemMapPakFile *this);",
        "cmt": ""
    },
    {
        "ea": "0xA87BF0",
        "kind": "func",
        "name": "CMemMapPakFile::Open",
        "proto": "bool __thiscall Open(CMemMapPakFile *this, LPCSTR lpFileName);",
        "cmt": ""
    },
    {
        "ea": "0xA87AF0",
        "kind": "func",
        "name": "CMemMapPakFile::Close",
        "proto": "void __thiscall Close(CMemMapPakFile *this);",
        "cmt": ""
    },
    {
        "ea": "0xA80DB0",
        "kind": "func",
        "name": "GPakDes::SetKey",
        "proto": "void *__thiscall SetKey(void *this, int);",
        "cmt": ""
    },
    {
        "ea": "0xA81C40",
        "kind": "func",
        "name": "GPakDes::BuildKeySchedule",
        "proto": "__int16 __thiscall BuildKeySchedule(_DWORD *this, int *);",
        "cmt": ""
    },
    {
        "ea": "0xA80DF0",
        "kind": "func",
        "name": "GPakDes::DecodeMixed",
        "proto": "int __thiscall DecodeMixed(void *this, int, int, int, _DWORD *, int);",
        "cmt": "GPakDes::DecodeMixed - flags&0x02 path. Byte-shuffle + DES over the first 20 blocks, then every 'cycle'-th block; cycle is derived from the decimal digit count of sizeCompressed."
    },
    {
        "ea": "0xA811C0",
        "kind": "func",
        "name": "GPakDes::DecodeHeaderOnly",
        "proto": "int __thiscall DecodeHeaderOnly(_DWORD *this, char *Src, int Size, char *, int *);",
        "cmt": "GPakDes::DecodeHeaderOnly - flags&0x04 path. Straight DES over at most the first 20 blocks; the rest is copied verbatim."
    },
    {
        "ea": "0xA81B20",
        "kind": "func",
        "name": "GPakDes::Permute_FP",
        "proto": "int __stdcall Permute_FP(_DWORD *);",
        "cmt": ""
    },
    {
        "ea": "0xA81BB0",
        "kind": "func",
        "name": "GPakDes::Permute_IP",
        "proto": "int __stdcall Permute_IP(_DWORD *);",
        "cmt": ""
    },
    {
        "ea": "0xA817C0",
        "kind": "func",
        "name": "GPakDes::DecryptChunk",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xA81970",
        "kind": "func",
        "name": "GPakDes::DecryptBlock",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0x6B45A0",
        "kind": "func",
        "name": "GPakEx::DecryptEntry",
        "proto": "char __userpurge DecryptEntry@<al>(_DWORD *@<ecx>, int@<ebp>, int, int, int, int, char *, size_t, void *, unsigned int, char);",
        "cmt": "GPakEx::DecryptEntry - modern (flags&0x80) encrypted-entry path. Takes the full entry name + length as key material."
    },
    {
        "ea": "0x6B4000",
        "kind": "func",
        "name": "GPakEx::CipherCtx_Ctor",
        "proto": "int __thiscall CipherCtx_Ctor(_DWORD);",
        "cmt": ""
    },
    {
        "ea": "0x6B43D0",
        "kind": "func",
        "name": "GPakEx::CipherCtx_Dtor",
        "proto": "int __thiscall CipherCtx_Dtor(_DWORD);",
        "cmt": ""
    },
    {
        "ea": "0x6B4E30",
        "kind": "func",
        "name": "GPakEx::GetPakInfoFromTable",
        "proto": "__int64 __cdecl GetPakInfoFromTable(__m128i *, int);",
        "cmt": ""
    },
    {
        "ea": "0x6B4E80",
        "kind": "func",
        "name": "GPakEx::VerifyStub",
        "proto": "char __stdcall VerifyStub(int, int, int, int);",
        "cmt": ""
    },
    {
        "ea": "0xCCC5A0",
        "kind": "func",
        "name": "zlib_uncompress",
        "proto": "int __cdecl zlib_uncompress(void *dst, unsigned int *pDstLen, const void *src, unsigned int srcLen);",
        "cmt": "zlib uncompress() - inflateInit_/inflate/inflateEnd wrapper (zlib 1.2.13)."
    },
    {
        "ea": "0x649710",
        "kind": "func",
        "name": "CFile::OpenFromPak",
        "proto": "bool __thiscall OpenFromPak(int this, CHAR *Src, int, char, char);",
        "cmt": ""
    },
    {
        "ea": "0x649230",
        "kind": "func",
        "name": "CFile::IsFileExistInPak",
        "proto": "char __cdecl IsFileExistInPak(void *Src, int);",
        "cmt": ""
    },
    {
        "ea": "0x146EB14",
        "kind": "data",
        "name": "g_pakMgr",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0x146EB10",
        "kind": "data",
        "name": "g_bReadFromDiskFirst",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF36900",
        "kind": "data",
        "name": "g_desBitMask",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF36998",
        "kind": "data",
        "name": "g_desPC1_C",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF369B4",
        "kind": "data",
        "name": "g_desPC1_D",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF36A00",
        "kind": "data",
        "name": "g_desPC2",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF36948",
        "kind": "data",
        "name": "g_desIP_Table",
        "proto": "",
        "cmt": ""
    },
    {
        "ea": "0xF36908",
        "kind": "data",
        "name": "g_desFP_Table",
        "proto": "",
        "cmt": ""
    }
]


def apply_types():
    n_err = idc.parse_decls(TYPES, idc.PT_REPLACE)
    print("[grf] parse_decls -> %d error(s)" % n_err)
    return n_err


def apply_symbols():
    named = typed = commented = 0
    missing = []
    for s in SYMBOLS:
        ea = int(s["ea"], 16)
        if not idaapi.is_loaded(ea):
            missing.append(s["ea"])
            continue
        if s["kind"] == "func" and not ida_funcs.get_func(ea):
            ida_funcs.add_func(ea)
        if ida_name.set_name(ea, s["name"],
                             ida_name.SN_NOCHECK | ida_name.SN_NOWARN | ida_name.SN_FORCE):
            named += 1
        if s["proto"] and idc.SetType(ea, s["proto"]):
            typed += 1
        if s["cmt"]:
            idc.set_func_cmt(ea, s["cmt"], 0)
            commented += 1
    print("[grf] named=%d typed=%d commented=%d missing=%s"
          % (named, typed, commented, missing or "none"))


def main():
    md5 = ida_nalt.retrieve_input_file_md5().hex()
    if md5 != EXPECT_MD5:
        print("[grf] WARNING: md5 mismatch")
        print("[grf]   expected %s" % EXPECT_MD5)
        print("[grf]   this idb %s" % md5)
        print("[grf]   addresses are probably wrong for this build")
    apply_types()
    apply_symbols()
    print("[grf] done")


main()
