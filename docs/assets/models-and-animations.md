# 3D Models, Scene Graphs, Animations & Particles (`.RSF`, `.ANM`, `.LNX`)

All 3D geometry in NASCAR 09—cars (`chevy_exterior.rsf`), cockpits, tracks (`Daytona.rsf`), pit props (`SAFETY_TRUCK.RSF`, `CAMPER_TWCS.RSF`), garage environments, and characters—uses EA Tiburon's **Little-Endian `.RSF`** container format (`3,939` files across all archives), paired with **Little-Endian `.ANM`** keyframed animations (`2,657` files) and **XML `.LNX`** particle systems (`58` files).

---

## 1. `.RSF` Container Layout (Little-Endian)

Even on Big-Endian Xbox 360, all integers and floats inside `.RSF` are **Little-Endian**, and every 4-character chunk tag is reversed ASCII (`INFO` → `OFNI`, `GEOM` → `MOEG`).

### 1.1 File Header & Top-Level Chunks
- **`0x00..0x0F`:** `"RSF\x00"` + `12` zero bytes.
- **`0x10..EOF`:** Sequential 16-byte-aligned chunks, each beginning with a `0x10`-byte header:
  - `0x00` (`4 B`): `tag`
  - `0x04` (`u32`): `version`
  - `0x08` (`u32`): `size` (total byte size including `0x10` header and 16-byte alignment padding)
  - `0x0C` (`u32`): `header_size` (`0x10`)

### 1.2 Complete Chunk Corpus (`3,939` `.RSF` Files)

| Tag | Meaning | Observed Versions & Count | Role |
| :--- | :--- | :--- | :--- |
| `OFNI` | `INFO` | v0 (`3,939`) | Source Maya `.mb` scene path (`u32 path_len` + ASCII + `\x00`) |
| `NBOJ` | `JOBN` | v0 (`3,827`) | Optional `0x20`-byte job/export metadata block |
| `MOEG` | `GEOM` | **v2 (`3,935`)**, **v1 (`4`)** | Vertex formats, vertex buffers, index buffers, draw primitives, named geometry objects & morphs |
| `RLCV` | `VCLR` | v0 (`88` track models) | Track vertex-color / instance table: `u32 count` followed by `68`-byte records (`4×4` `f32` matrix + `u32` metadata) |
| `TXET` | `TEXT` | v0 (`3,939`) | Texture slot name + asset path table |
| `RDHS` | `SHDR` | v0 (`3,939`) | Shader `.fx` reference table |
| `LTAM` | `MATL` | v1 (`3,939`) | Material definitions (shader index, technique string, typed parameter list) |
| `FRGS` | `SGRF` | v0 (`3,939`) | Recursive scene-graph tree (`SGNode*`) |

### 1.3 Coordinate System
- Right-handed meters: `+X` = car width (`[-0.97, +0.97] m`), `+Y` = up (`[0.0, 1.38] m`), `+Z` = forward toward front bumper (`[-2.56, +2.54] m`).

---

## 2. `MOEG` (`GEOM`) Geometry Sections

`MOEG` contains five sequential tables:

### 2.1 Vertex Formats (`TMFV` / `VFMT`)
`u32 num_vf`, repeated `num_vf` times: `"TMFV"`, `u32 str_len`, ASCII descriptor + `\x00`.
Token syntax: `<semantic>:<hex_offset>:<hex_pad>:<type>` (e.g., `p0:00:00:4f16 n0:08:00:3s10n b0:0C:00:3s10n t0:10:00:4f16 i0:18:00:4u8 w0:1C:00:4u8n`).

**All `16` Observed Attribute Pairs Across All `3,939` `.RSF` Files:**

| Semantic | Meaning | Observed Types & Counts | Encoding |
| :--- | :--- | :--- | :--- |
| `p0` | `POSITION` | `3f32` (`3,666×` tracks/props), `4f16` (`210×` cars, `W=1.0`) | LE `float32×3` or LE `float16×4` |
| `n0` | `NORMAL` | `3s10n` (`3,825×`), `3f32` (`8×`) | Xbox `DEC3N` (`10-10-10-2` signed `/511`) or LE `float32×3` |
| `b0` | `BINORMAL` | `3s10n` (`30×`), `3f32` (`8×`) | `DEC3N` or LE `float32×3` |
| `g0` | `TANGENT` | `3s10n` (`8×`), `3f32` (`8×`) | `DEC3N` or LE `float32×3` |
| `t0` | `TEXCOORD_0` | `2f16` (`3,848×`), `4f16` (`20×`), `2f32` (`7×`) | LE `float16` or LE `float32` |
| `t1` | `TEXCOORD_1` | `2f32` (`7×`) | Secondary UV channel (track overlays/lightmaps) |
| `c0` | `COLOR_0` | `4f16` (`3,751×`), `4f32` (`3×`) | Vertex color / baked AO |
| `i0` | `JOINTS_0` | `4u8` (`75×`) | 4× `uint8` skinning bone indices |
| `w0` | `WEIGHTS_0` | `4u8n` (`75×`) | 4× `uint8` normalized weights (`/ 255.0`) |

### 2.2 Vertex Streams (`MRTS`), Index Streams (`XDNI`) & Primitives (`HSEM`)
- **`MRTS` (`21 B` header + raw bytes):** `"MRTS"`, `5 B` flags (`0`), `u32 vertex_count`, `u32 stride`, `u32 vf_index`, `vertex_count * stride` bytes.
- **`XDNI` (`17 B` header + raw bytes):** `"XDNI"`, `5 B` flags (`0`), `u32 index_count`, `"61DI"` (`u16` LE) or `"23DI"` (`u32` LE), index bytes.
- **`HSEM` (`44 B` each):** `"HSEM"`, `u32 unk0`, `"TSLT"` (`TLST` triangle list), `u32 unk1`, `u32 unk2`, `u32 tri_count` (`index_count // 3`), `u32 base_vtx_or_flags`, `u32 unk3 (1)`, `u32 unk4 (1)`, `u32 vstream_index`, `u32 istream_index`.

### 2.3 Named Geometry Objects (`MOEG` entries) & Stream Binding Caveat
- Repeated `num_moeg` times: `"MOEG"`, `u32 unk0 (8)`, `u32 name_len`, ASCII name + `\x00` (e.g., `"LOD_12000|roof|roofShape"`), metadata/bounds, `u32 hsem_count`, `(hsem_index, material_index)` pairs, plus optional morph-target/blendshape deltas on deformable car panels.
- **Critical Binding Rule:** `MRTS` stream indices are grouped by material/render bucket rather than `FRGS` traversal order (e.g., in `chevy_exterior.rsf`, `MRTS[12, 25, 38, 49]` are the 4 LODs of `boot` + rear wing, whereas `SGNodeRenderable[12]` in `FRGS` is `LOD_12000|roof|roofShape`). Any arbitrary-topology `.glb`/`.obj` → `.RSF` converter MUST bind submeshes through the `MOEG` named-object table (`name` → `(hsem_index, material_index)`) rather than assuming `MRTS[i] == SGNodeRenderable[i]`!

---

## 3. Materials (`TXET`, `RDHS`, `LTAM`) & Scene Graph (`FRGS`)

### 3.1 `TXET` & `RDHS`
- **`TXET`:** `u32 count`, then `"TXET"`, `u32 slot_len` + `slot_name`, `u32 path_len` + `tex_path`.
- **`RDHS`:** `u32 count`, then `"RDHS"`, `u32 path_len` + `shader_path` (e.g., `car_paint.fx`, `car_glass.fx`, `car_tire.fx`).

### 3.2 `LTAM` (`MATL`, `version = 1`)
`u32 count`, then per material: `"LTAM"`, `u32 unk0 (0)`, `u32 name_len` + `name` (`len + 1` with `\x00`), `u32 shader_index`, `u32 tech_len` + `technique` (`len + 1`), `u32 unk1 (2)`, `u32 param_count`, and typed parameters (`4 B type_tag`, `u32 unk (1)`, `u32 param_name_len` + `param_name`, value):

| Parameter `type_tag` | Size | Type | Examples |
| :--- | :---: | :--- | :--- |
| `"xet\x00"` (`tex\0`) | `4 B` | `u32` `txet_index` | Diffuse, normal, specular, reflection texture slots |
| `"23f\x00"` (`f32`) | `4 B` | `f32` | `specularCosinePower`, `uDirection` |
| `"23i\x00"` (`i32`) | `4 B` | `i32` | `uTireIndex` |
| `"3v\x00\x00"` | `12 B` | `f32[3]` | `specColor` |
| **`"4v\x00\x00"`** | `16 B` | `f32[4]` | Track/garage UV scale & translate (`colorUvScaleTranslate`, `normalUvScaleTranslate`, `dirtLowUvScaleTranslate`, `trackModUvScaleTranslate`) |

### 3.3 `FRGS` (`SGRF`) Complete Node Census
All `9` observed `SGNode*` types across all `3,939` `.RSF` files:
- `SGNodeTransform` (`331,744`) — `4×4` `f32` transform matrix + children
- `SGNodeMayaLight` (`42,462`) — Track/garage light nodes
- `SGNodeRenderable` (`40,938`) — Renderable mesh + optional skinning joint list
- `SGNodeGroup` (`23,437`) — Hierarchy grouping node
- `SGNodeLocator` (`7,072`) — Empty transform locators (effects, camera/pit anchors)
- `SGNodeJoint` (`1,408`) — Skeletal/damage rig joints (e.g., `trunk_tether_joint`, `frontleftarch_bend_joint`)
- `SGNodeBoundingVolume` (`46`) — Culling/bounds volumes
- `SGNodeLattice` (`16`) — Car crush deformation lattice
- `SGNodeLODTransform` (`1`) — Explicit LOD distance switcher

---

## 4. Keyframed Animations (`.ANM`, `2,657` Files)

All `2,654` non-empty `.anm` files (`1,018` depth-0 + `1,639` depth-2 inside `pitmanager.ast`) share a unified Little-Endian header:
- **`0x00..0x1B` (`28 B`):** `u32 version (1)`, `u32 type (1)`, `u32 root_count (1)`, `u32 reserved (0)`, timing/flags (`8 B`), `u32 data_hint`.
- **Node Tracks (`0x1C..`):** `u32 active (1)`, `u32 name_len` + ASCII bone/blendshape name (`"Root"`, `"frontmainjoint"`, `"chassisfront"`, `"blendshape"`), followed by:
  - `u32 pos_count` + `f32[pos_count]` timestamps + `f32[pos_count * 3]` XYZ translations
  - `u32 rot_count` + `f32[rot_count * 4]` XYZW quaternions

---

## 5. Particle Systems (`.LNX`, `58` Files)

Plain-text XML (`29` in `qkl_fe2ig.ast` + `29` in `particles.ast`, e.g., `draftwake.lnx`, tire smoke, sparks):
```xml
<particleSystem>
  <particleEffect name="...">
    <particleGroup name="...">
      <state>
        <particleAction>
          <parameter name="..." value="..." />
        </particleAction>
      </state>
    </particleGroup>
  </particleEffect>
</particleSystem>
```
Contains `6,562` `<parameter>` nodes across `698` `<particleAction>` definitions — directly editable as structured XML/JSON.

---

## 6. Converter Upgrade Checklist (`python/tools/rsf_model.py`)

Current `rsf_model.py` supports in-place vertex position & UV editing (same vertex count) via `.glb`. To match `F1_CE_PS3`'s painless 3D workflow, upgrade it to:
1. **Parse `MOEG` named-object table explicitly** so exported `.glb` nodes carry exact `MOEG` object names and accurate `LTAM` material bindings (fixing the `MRTS[i] != SGNodeRenderable[i]` mismatch).
2. **Support arbitrary-topology `.glb`/`.obj` rebuild** (changing vertex & triangle counts per submesh, rewriting `MRTS`, `XDNI`, `HSEM`, and updating `MOEG` chunk size with 16-byte alignment padding while preserving `RLCV`, `LTAM`, and `FRGS` untouched!).
3. **Support all `16` `TMFV` pairs** (including `n0`/`b0`/`g0:3f32`, `t1:2f32`, `c0:4f32`, `i0`/`w0` preservation) and `LTAM` `4v\x00\x00` + `MOEG v1` (`4` files).
4. **Export embedded textures alongside `.glb`** (like `F1_CE_PS3`'s `--models`) so Blender opens the car/track pre-textured out of the box!
