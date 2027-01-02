// No ray-tracing types here (see rt_types.slang): their capabilities conflict with `discard` in fragment shaders.

// The limits and binding slots, which C++ includes too.
__exported import limits;
__exported import shared_constants;
// ObjMaterial.alphaMode's values, which C++ includes too.
__exported import alpha_mode;
import fog;
import sky_visibility;

// Vertex layout (matches Src/shared/scene/Vertex.hpp).
struct Vertex
{
    float3 position;
    float3 normal;
    float4 color;
    float2 texture_coords;
    // xyz = tangent direction, w = handedness (+-1); see Vertex.hpp.
    float4 tangent;
    // TEXCOORD_1; a copy of texture_coords when the asset has none.
    float2 texture_coords1;
};

// Material (matches Src/shared/scene/ObjMaterial.hpp, scalar layout).
struct ObjMaterial
{
    float3 diffuse;
    float3 emission;
    float shininess;
    float dissolve;
    int textureID;
    float alphaCutoff;
    float3 uv_transform_row0;
    float3 uv_transform_row1;
    float metallic;
    float roughness;
    int emissiveTextureID;
    int normalTextureID;
    float normalScale;
    int metallicRoughnessTextureID;
    float3 normal_uv_transform_row0;
    float3 normal_uv_transform_row1;
    float3 metallic_roughness_uv_transform_row0;
    float3 metallic_roughness_uv_transform_row1;
    float3 emissive_uv_transform_row0;
    float3 emissive_uv_transform_row1;
    int unlit;
    int alphaTextureID;
    int uv1SlotMask;
    int alphaMode;
    int occlusionTextureID;
    float occlusionStrength;
    float3 occlusion_uv_transform_row0;
    float3 occlusion_uv_transform_row1;
    float4 dielectric;
    float4 lobes; // material_layers' first row, and its second
    float4 sheen;
    float4 glass; // lay_glass' first row, and its second
    float4 absorption;
    float4 film; // lay_film's row
};

// MeshWinding's values in ObjectDescription.hpp, but its 0.
static const uint WINDING_REVERSED = 1u;
static const uint WINDING_UNSURE = 2u;

// Buffer-reference types: Slang T* maps to SPIR-V PhysicalStorageBuffer.
struct Vertices { Vertex v[]; }
struct Indices { int3 i[]; }
struct MaterialIDs { int i[]; }
struct Materials { ObjMaterial m[]; }

// Matches ObjectDescription.hpp. Pointers, not uint64_t: an integer address needs shaderInt64, which v3dv lacks.
struct ObjectDescription
{
    Vertices* vertex_address;
    Indices* index_address;
    MaterialIDs* material_index_address;
    Materials* material_address;
    uint texture_offset;
    uint winding; // WINDING_REVERSED or WINDING_UNSURE while a pose mirrors the mesh or some of its joints
    uint double_sided; // nonzero where glTF has the back faces drawn too
    uint many_places; // nonzero where more than one instance shows the mesh
    uint last_texture; // the model's highest textureID that the arrays hold
    uint pad0;
};

// Clamped: a model past the arrays' end samples a wrong slot rather than out of bounds.
int resolve_texture_slot(ObjectDescription obj, int textureID)
{
    return int(obj.texture_offset) + clamp(textureID, 0, int(obj.last_texture));
}

int resolve_texture_slot(ObjectDescription obj, ObjMaterial material)
{
    return resolve_texture_slot(obj, material.textureID);
}


struct DirectionalLightData
{
    float4 direction; // the way the light travels; w = the sky's ambient strength
    float4 color; // w = radiance
};

struct GlobalUBO
{
    float4x4 projection;
    float4x4 view;
    float4x4 inv_projection;
    float4x4 inv_view;
};

// Clip to world for camera_ray, built from the two inverses GlobalUBO carries rather than a third matrix in its layout.
float4x4 clip_to_world(GlobalUBO ubo)
{
    return mul(ubo.inv_view, ubo.inv_projection);
}

struct SceneUBO
{
    DirectionalLightData dirLight;
    uint pcfRadius;
    float cascadedShadowIntensity;
    uint numCascades;
    uint punctualShadowCount;
    float4 cascadeSplits;
    float4 cascadeBiasScales;
    float4x4 cascadeLightSpaceMatrices[CASCADE_COUNT];
    float4 view_dir;
    float4 cam_pos;
    float4 cloudLightMarch;
    float4 cloudMeshScale;
    float4 cloudMeshOffset;
    float4 cloudParameters;
    float4 cloudAmbientTop;
    float4 cloudAmbientBottom;
    float4 iblParams; // x: 1 when the skybox's baked maps light the scene, y: the prefiltered map's top mip, z: their yaw about up
    float4 screenOcclusion; // x: SSAO strength (0 off), y: the depth of a point infinitely far away, z: contact shadows' length (0 off), w: the materials' texture level bias
    uint4 lightTiles; // xy: the tile grid's tiles across and down, 0 shading every light; zw unused
    float4 cloudShadow; // x: 1 while the clouds shadow the sun, so CLOUD_SHADOW_BINDING holds this frame's bake
    float4 sunDisk; // x: tangent of the sun's angular radius, 0 is hard; y, z: rays find the sun's, the sky's share; w: bent normals
    float4 skyGround; // rgb: the sunlit ground's radiance under a photo sky, 0 where the bake holds a ground
    FogParams fog;
    SkyVisibilityGrid skyVisibility;
    float4 debugView; // x: DEBUG_VIEW_*, 0 for the lit picture, y: the depth view's reach, z: up to which roughness surfaces mirror
};