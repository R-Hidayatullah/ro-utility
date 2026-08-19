/* Ragexe.exe map trio (.gat / .gnd / .rsw) - reconstructed types
   Loaders:  C3dAttr   sub_77FF90   ("GRAT")
             C3dGround sub_785140 -> sub_785AB0 -> sub_785CD0   ("GRGN")
             CWorld    sub_798A90                               ("GRSW")
             CWorld's trailing tree   sub_A330F0

   Validated against every map file in data.grf: 1,012 .gat, 1,003 .gnd and
   1,012 .rsw. All 1,012 .gat and all 1,012 .rsw are consumed to their last
   byte. 1,002 of 1,003 .gnd are; the exception is noted below. The readers
   shipped in bifrost/src/formats/inspect.cpp were run over the same 3,027
   files and agree.

   All three open the same way: a four-byte tag, then major and minor as two
   separate bytes, which the client compares as one 16-bit value. Accepted
   ranges are 1.0-1.3 for .gat, 1.7 and later for .gnd, and up to 2.6 for .rsw.
   Retail data uses .gat 1.2/1.3, .gnd 1.7/1.8/1.9 and .rsw 1.9 through 2.6. */
#ifndef MAP_TYPES_H
#define MAP_TYPES_H

/* ---------------------------------------------------------------- .gat ---
   Header is 14 bytes and the rest is one fixed cell per grid square, so a
   whole file is exactly 14 + 20 * width * height. Observed grids run from
   48x48 to 416x404. */

struct GatHeader
{
  char magic[4];                /* "GRAT", compared with strcmp             */
  unsigned char major;          /* must be 1                                */
  unsigned char minor;          /* must be <= 3                             */
  unsigned int width;
  unsigned int height;
};

struct GatCell                  /* 20 bytes, width*height of them           */
{
  float height[4];              /* the square's four corner heights         */
  unsigned int type;            /* 0 walkable, 1 blocked, 5 cliff-snipeable
                                   are the common values; 6 also appears.
                                   Version 1.3 keeps a flag in bit 31 that
                                   the loader masks off as it reads.        */
};

/* ---------------------------------------------------------------- .gnd ---
   Variable-length and read strictly in order:

     char  magic[4];            "GRGN"
     u8    major, minor;        major 1, minor >= 7
     u32   width, height;
     f32   zoom;
     u32   textureCount;
     u32   textureNameLength;   80 in every retail file
     char  textures[textureCount][textureNameLength];
     u32   lightmapCount;
     u32   lightmapW, lightmapH, lightmapCells;    always 8, 8, 1
     u8    lightmaps[lightmapCount][256];          8*8, one byte + three
     u32   tileCount;
     u8    tiles[tileCount][40];
     u8    cells[width*height][28];
     -- and for 1.8 and later only, sub_785CD0 appends:
     u8    head[24];
     u32   a, b;
     u8    entries[a*b][stride];   stride 4 when minor == 8, 24 when 9

   The one file that does not end cleanly is data/2009rwc_03.gnd: version 1.7,
   50x50, with 90,792 bytes past its cell array. Since 1.7 has no tail block
   the client stops after the cells and never reads them either, so a faithful
   reader should report the surplus rather than treat it as corruption. */

struct GndHeader
{
  char magic[4];                /* "GRGN"                                   */
  unsigned char major;          /* must be 1                                */
  unsigned char minor;          /* must be > 6                              */
  unsigned int width;
  unsigned int height;
  float zoom;
  unsigned int textureCount;
  unsigned int textureNameLength;
};

/* ---------------------------------------------------------------- .rsw ---
   The most version-dependent of the three. Fields appear only at or past the
   version that introduced them; when absent the loader substitutes a default.
   Reading order, with the gate the client applies:

     char  magic[4];                    "GRSW"
     u8    major, minor;                rejected past 2.6
     u32   build;                       2.5+
     u8    unnamed;                     2.2+
     char  iniFile[40];                 read and discarded
     char  gndFile[40];
     char  gatFile[40];                 1.4+
     char  scrFile[40];
     -- water block, absent entirely from 2.6:
     f32   level;                       1.3+
     u32   type;  f32 waveHeight, waveSpeed, wavePitch;   1.8+
     u32   animSpeed;                   1.9+
     -- light block:
     i32   longitude, latitude;         1.5+
     f32   diffuse[3], ambient[3];      1.5+
     u32   unnamed;                     1.7+
     i32   unnamed[4];                  1.6+   see note below
     u32   objectCount;
     ... objectCount records, each a u32 type then a body ...
     RswTreeNode tree[1365];            major 2 with minor != 0

   The four words gated on 1.6 default to -500, 500, -500, 500 when the file
   predates them, which reads like a bounding box -- but retail values do not
   have that shape (prontera stores 9, 34004, 512, 0), so they are left
   unnamed here. Their offsets are certain: every one of the 1,012 files still
   ends exactly on its last byte.

   Object bodies are fixed per type. Across the corpus: 757,115 models,
   68,087 lights, 32,033 effects and 24,065 sounds, and no other type value
   occurs -- which matters, because the client's switch silently ignores an
   unknown type without consuming its body and would read every later object
   from the wrong offset. */

struct RswModelObject           /* type 1 */
{
  /* Present on 1.3 and later, ahead of the body: */
  char name[40];
  unsigned int animationType;
  float animationSpeed;         /* forced to 1.0 unless 0 < speed <= 100    */
  unsigned int blockType;
  unsigned char unnamed;        /* 2.6 only, and only from build 186 on     */
  /* The 196-byte body: */
  char modelName[80];
  char nodeName[80];
  float position[3];
  float rotation[3];
  float scale[3];
};

struct RswLightObject           /* type 2, 108 bytes */
{
  char name[80];
  float position[3];
  float color[3];
  float range;
};

struct RswSoundObject           /* type 3, 192 bytes; major 1 stops at 188 */
{
  char name[80];
  char waveName[80];
  float position[3];
  float volume;
  unsigned int width;
  unsigned int height;
  float range;
  float cycle;                  /* major 2 only                             */
};

struct RswEffectObject          /* type 4, 116 bytes */
{
  char name[80];
  float position[3];
  unsigned int id;
  float delay;
  float parameters[4];
};

/* sub_A330F0 reads twelve floats per node and recurses four ways until it has
   gone five deep, so the tree is 1 + 4 + 16 + 64 + 256 + 1024 = 1365 nodes of
   48 bytes: 65,520 bytes, which is exactly what every version 2 file carries
   past its object list. */
struct RswTreeNode
{
  float max[3];                 /* read into +32, +36, +40                  */
  float min[3];                 /* +20, +24, +28                            */
  float halfSize[3];            /* +56, +60, +64                            */
  float center[3];              /* +44, +48, +52                            */
};

#endif /* MAP_TYPES_H */
