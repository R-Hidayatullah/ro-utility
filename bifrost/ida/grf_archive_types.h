/* Ragexe.exe GRF/GPak archive subsystem - reconstructed types
   module md5 b536688c0f06f385b715b37b5c667b99
   Entry stride 0x120; header 46 bytes; v2 record 17 bytes; v3 record 21 bytes. */
#ifndef GRF_ARCHIVE_TYPES_H
#define GRF_ARCHIVE_TYPES_H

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


#endif
