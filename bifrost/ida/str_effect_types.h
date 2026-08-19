/* Ragexe.exe .str effect animations - reconstructed types
   Loader: CEZeffectRes::Load at sub_784770; the class registers itself for
   extension "str" under "texture\effect\" in sub_4463E0, and its vftable is
   ??_7CEZeffectRes@@6B@ at 0xef8d84.

   Validated against all 2,324 .str entries in data.grf: every file is consumed
   to its last byte by the layout below, with no trailing bytes and no
   truncations. The shipped reader in bifrost/src/formats/inspect.cpp agrees
   with an independent Python reader on layer, texture and keyframe counts for
   all 2,324.

   Two things worth knowing about the loader:

   - It reads the 4-byte signature and throws it away. The string "STRM"
     appears nowhere in Ragexe.exe. Only the version is checked, against 148,
     failing with "LoadAniClip: Version is incorrect".
   - Its ceilings come from the object it allocates up front (operator new of
     0xD350 in sub_784680, then 60 layer sub-objects of 0x380 bytes): 60 layers,
     and 110 texture names per layer. Names past a layer's count are pointed at
     the literal "1.bmp". A file exceeding either limit would be quietly
     truncated rather than rejected; no retail file does. Observed maxima are
     60 layers, 54 names and 221 keyframes.

   Header field order is as the loader reads it: it stores frame rate into
   this+69 and duration into this+68, i.e. the earlier field on disk is the
   rate. Corpus agrees -- offset 8 is 60 in every single file, while offset 12
   varies (60, 120, 59, 90, 40, 30, ...). */
#ifndef STR_EFFECT_TYPES_H
#define STR_EFFECT_TYPES_H

/* File header, 36 bytes. The trailing 16 bytes are zero in all 2,324 files. */
struct StrHeader
{
  char magic[4];                /* +0   "STRM", read and discarded            */
  unsigned int version;         /* +4   must be 148                           */
  unsigned int fps;             /* +8   -> res+276; always 60 in retail data  */
  unsigned int frames;          /* +12  -> res+272; animation length          */
  unsigned int layerCount;      /* +16  -> res+280; <= 60                     */
  unsigned int reserved[4];     /* +20  skipped by the loader, always zero    */
};

/* Then `layerCount` of these, variable-sized and packed back to back:

     unsigned int textureCount;
     char         textureNames[textureCount][128];   NUL-padded, CP949
     unsigned int keyCount;
     StrKeyframe  keys[keyCount];                    124 bytes each

   In memory a layer is a fixed 896-byte record; the names land at layer+448 as
   110 pointers, the key count at layer+888 and the key array at layer+892. The
   444 bytes between the count and the names are runtime state, not file data. */

/* One keyframe, 124 bytes.

   The record size and count come from the loader (it allocates 124 * keyCount
   and reads straight into it), but the loader never looks inside a keyframe --
   the renderer does, and it caches the array pointer in a register, so the
   field layout below is reconstructed from the corpus rather than read off the
   client. Confidence differs by field and is noted.

   Certain, from 185,898 keyframes:
     +4 type is 0 or 1 only. Both blend fields are zero in exactly the 47,254
     keyframes where type == 1 and non-zero in all 138,644 where it is 0, so
     type-1 records carry no render state.
     +112 and +116 only ever hold valid D3DBLEND values (1..12). The dominant
     pair is SRCALPHA -> DESTALPHA.

   Inferred from value ranges, and consistent across the corpus:
     +8/+12 track position, +48..+79 an axis-aligned quad (x0..x3 then y0..y3;
     the corner pairs share ranges as that ordering predicts), +16..+47 a UV
     rect that is the trivial 0/1 mapping in every retail file, +96..+108 a
     colour in 0..255 per component. */
struct StrKeyframe
{
  int frame;                    /* +0    0..619 observed                      */
  int type;                     /* +4    0 = full key, 1 = interpolation      */
  float x;                      /* +8   */
  float y;                      /* +12  */
  float uv[8];                  /* +16   always (0,0,1,1,0,0,1,1) in retail   */
  float xy[8];                  /* +48   x0..x3 then y0..y3                   */
  float animFrame;              /* +80   -1 for a still texture, else 0..30   */
  int animType;                 /* +84   0..6, overwhelmingly 0               */
  float delay;                  /* +88   +inf where nothing animates; finite
                                         values are 1/N rates, 1/150 .. 1     */
  float angle;                  /* +92  */
  float color[4];               /* +96   0..255 per component                 */
  unsigned int srcBlend;        /* +112  D3DBLEND, 0 when type == 1           */
  unsigned int dstBlend;        /* +116  D3DBLEND, 0 when type == 1           */
  unsigned int mtPreset;        /* +120  0 or 1; 1 in only 60 keyframes       */
};

#endif /* STR_EFFECT_TYPES_H */
