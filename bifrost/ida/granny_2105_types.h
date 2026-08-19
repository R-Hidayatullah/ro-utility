/* Granny 2.1.0.5 runtime types, as consumed by Ragexe.exe
   granny2.dll  230,455 bytes, ImageBase 0x10000000, x86 (PE32), 522 exports
   Version gate: GrannyVersionsMatch_(2, 1, 0, 5) at sub_78A7A0 / sub_78E4A0.

   Two independent sources agree byte-for-byte on every offset below:
     1. the client's own field accesses (IDA, addresses noted per struct), and
     2. the type tables granny2.dll exports about itself (GrannyFileInfoType,
        GrannyModelType, ...), walked as granny_data_type_definition records.

   granny_data_type_definition is 32 bytes in this build:
     int32 Type; char *Name; def *ReferenceType; int32 ArrayWidth; int32 Extra[3];
   -- i.e. it already carries the trailing pointer slot, so the array stride is
   32 and not the 28 that a 2.1-era header would suggest. Detected empirically:
   a 28-byte walk terminates after the first member.

   DELTAS vs. the modern SDK in external_source/Granny-3D-SDK-main. Only three
   structs differ, but the first one is the trap: every field in granny_file_info
   sits 4 bytes later than the modern header says, because 2.1.0.5 begins the
   struct with a string-table reference that later versions dropped. Building
   against the modern granny.h and talking to this DLL reads TextureCount out of
   FromFileName and Models out of TrackGroupCount.

     granny_file_info  +4 shift throughout (leading _GrannyFileStringTable)
     granny_skeleton   no LODType, no ExtendedData (12 bytes, not 24)
     granny_model      no ExtendedData (84 bytes, not 92)

   granny_mesh, granny_texture, granny_pixel_layout, granny_material_binding,
   granny_model_mesh_binding and the PNT332 vertex layout are unchanged. */
#ifndef GRANNY_2105_TYPES_H
#define GRANNY_2105_TYPES_H

/* granny_file_info -- 88 bytes.
   Client reads: +16/+20 textures (sub_78A7A0), +36 skeletons (sub_78A7A0),
   +64/+68 models (sub_78E4A0), +80/+84 animations (sub_78E4A0).
   The leading reference is what shifts everything by 4. */
struct granny_file_info_2105
{
  void *_GrannyFileStringTable;          /* +0   absent in the modern SDK    */
  struct granny_art_tool_info *ArtToolInfo;  /* +4  */
  struct granny_exporter_info *ExporterInfo; /* +8  */
  const char *FromFileName;              /* +12  */
  int TextureCount;                      /* +16  */
  struct granny_texture **Textures;      /* +20  */
  int MaterialCount;                     /* +24  */
  struct granny_material **Materials;    /* +28  */
  int SkeletonCount;                     /* +32  */
  struct granny_skeleton **Skeletons;    /* +36  */
  int VertexDataCount;                   /* +40  */
  struct granny_vertex_data **VertexDatas;   /* +44  */
  int TriTopologyCount;                  /* +48  */
  struct granny_tri_topology **TriTopologies;/* +52  */
  int MeshCount;                         /* +56  */
  struct granny_mesh **Meshes;           /* +60  */
  int ModelCount;                        /* +64  */
  struct granny_model **Models;          /* +68  */
  int TrackGroupCount;                   /* +72  */
  struct granny_track_group **TrackGroups;   /* +76  */
  int AnimationCount;                    /* +80  */
  struct granny_animation **Animations;  /* +84  */
                                         /* no ExtendedData in this build   */
};

/* granny_skeleton -- 12 bytes. Client reads BoneCount at +4 to size the
   world/local poses (sub_78E4A0, sub_78FED0). */
struct granny_skeleton_2105
{
  const char *Name;                      /* +0  */
  int BoneCount;                         /* +4  */
  struct granny_bone *Bones;             /* +8  */
};

/* granny_model -- 84 bytes. InitialPlacement is a granny_transform
   (int32 Flags + Position[3] + Orientation[4] + ScaleShear[3][3] = 68 bytes).
   Client reads +4, +76 and +80 (sub_78E4A0, sub_78FED0). */
struct granny_model_2105
{
  const char *Name;                      /* +0  */
  struct granny_skeleton_2105 *Skeleton; /* +4  */
  unsigned char InitialPlacement[68];    /* +8   granny_transform            */
  int MeshBindingCount;                  /* +76  */
  struct granny_model_mesh_binding *MeshBindings; /* +80, 4 bytes per entry  */
};

/* granny_mesh -- 44 bytes, identical to the modern SDK.
   Client reads MaterialBindingCount/+MaterialBindings at +20/+24 (sub_78FED0)
   to walk materials for GrannyGetMaterialTextureByType. */
struct granny_mesh_2105
{
  const char *Name;                      /* +0  */
  struct granny_vertex_data *PrimaryVertexData;   /* +4  */
  int MorphTargetCount;                  /* +8  */
  struct granny_morph_target *MorphTargets;       /* +12 */
  struct granny_tri_topology *PrimaryTopology;    /* +16 */
  int MaterialBindingCount;              /* +20 */
  struct granny_material_binding *MaterialBindings; /* +24, 4 bytes per entry */
  int BoneBindingCount;                  /* +28 */
  struct granny_bone_binding *BoneBindings;       /* +32 */
  void *ExtendedDataType;                /* +36  granny_variant             */
  void *ExtendedDataObject;              /* +40  */
};

/* granny_texture -- 76 bytes, identical to the modern SDK.
   The client rejects anything but a single-image ColorMapTextureType:
   sub_78A7A0 tests `tex[1] || tex[15] != 1`, i.e. TextureType(+4) == 0 and
   ImageCount(+60) == 1, and reports
   "This sample only works with single-image : ColorMapTextureType textures". */
struct granny_texture_2105
{
  const char *FromFileName;              /* +0   key for the texture cache   */
  int TextureType;                       /* +4   must be 0 (ColorMap)        */
  int Width;                             /* +8  */
  int Height;                            /* +12 */
  int Encoding;                          /* +16 */
  int SubFormat;                         /* +20 */
  int Layout[9];                         /* +24  granny_pixel_layout:
                                                 BytesPerPixel,
                                                 ShiftForComponent[4],
                                                 BitsForComponent[4]          */
  int ImageCount;                        /* +60  must be 1                   */
  struct granny_texture_image *Images;   /* +64 */
  void *ExtendedDataType;                /* +68 */
  void *ExtendedDataObject;              /* +72 */
};

/* The vertex format the client deforms/copies into, everywhere: 32 bytes.
   GrannyPNT332VertexType = Position[3], Normal[3], TextureCoordinates0[2].
   Confirms the `32 * GrannyGetMeshVertexCount(mesh)` scratch sizing. */
struct granny_pnt332_vertex
{
  float Position[3];                     /* +0  */
  float Normal[3];                       /* +12 */
  float TextureCoordinates0[2];          /* +24 */
};

/* The client's per-mesh runtime record, 28 bytes, built by sub_78FED0 and by
   the inline copy of it in sub_78E4A0. Not a Granny type -- Gravity's own. */
struct C3dGrannyMeshBinding
{
  struct granny_mesh_2105 *Mesh;         /* +0   Model->MeshBindings[i].Mesh  */
  void *MeshBinding;                     /* +4   GrannyNewMeshBinding(m,s,s)  */
  void *MeshDeformer;                    /* +8   0 when GrannyMeshIsRigid     */
  unsigned short *Indices;               /* +12  GrannyCopyMeshIndices(m,2,p)
                                                 -- 2 bytes per index         */
  struct granny_pnt332_vertex *Vertices; /* +16  rigid only: CopyMeshVertices;
                                                 0 for deformable meshes      */
  int MaterialCount;                     /* +20  = Mesh->MaterialBindingCount */
  void **Textures;                       /* +24  resolved per material by
                                                 FromFileName strcmp          */
};

#endif /* GRANNY_2105_TYPES_H */
