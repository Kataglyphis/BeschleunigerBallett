// Host mirror of the scene UBO; BuildIntegrity.SharedStructOffsetsMatchTheCompiledSpirv pins its layout.
#pragma once
#include "common/Fog.hpp"
#include "common/HostDeviceGlmAliases.hpp"
#include "common/host_device_shared_vars.hpp"

#include <array>

#include <glm/gtc/matrix_transform.hpp>
namespace Kataglyphis::VulkanRendererInternals {

struct DirectionalLightData
{
    vec4 direction;// the way the light travels; w = the sky's ambient strength
    vec4 color;// w = radiance
};

struct SceneUBO
{
    // Directional light
    DirectionalLightData dirLight;

    uint pcfRadius;
    float cascadedShadowIntensity;
    uint numCascades;

    // Cube shadow maps drawn this frame (0: punctual lights unshadowed); also std140's pad before cascadeSplits.
    uint punctualShadowCount;

    // Cascaded shadow maps
    vec4 cascadeSplits;// up to 4 cascades
    static_assert(CASCADE_COUNT <= 4,
      "cascadeSplits is a single vec4 - a fourth-plus cascade would write past its end");
    // The shadow bias scale per cascade, in the splits' four-slot layout.
    vec4 cascadeBiasScales;
    mat4 cascadeLightSpaceMatrices[CASCADE_COUNT];

    // Camera: both .w are filler (SceneUboMarshal.hpp).
    vec4 view_dir;
    vec4 cam_pos;

    // Clouds: see docs/source/clouds.md § UBO packing.
    vec4 cloudLightMarch;
    vec4 cloudMeshScale;
    vec4 cloudMeshOffset;
    vec4 cloudParameters;
    // The sky's hemisphere means the clouds scatter; both .w are filler.
    vec4 cloudAmbientTop;
    vec4 cloudAmbientBottom;
    // x: 1 when the skybox's baked maps light the scene (AmbientMaps), y: the prefiltered map's top mip, z: their yaw.
    vec4 iblParams;
    // x: SSAO strength (0 off), y: gtao_nearness's depth at infinity, z: contact shadows' length (0 off), w: texture level bias.
    vec4 screenOcclusion;
    // xy: the tile grid's tiles across and down, 0 shading every light (light_tiles.slang); zw unused.
    uvec4 lightTiles;
    // x: 1 while the clouds shadow the sun, so CLOUD_SHADOW_BINDING holds this frame's bake; yzw are filler.
    vec4 cloudShadow;
    // x: tangent of the sun's angular radius, 0 is hard; y, z: 1 while rays find its, the sky's share; w: bent normals.
    vec4 sunDisk;
    // The sunlit ground's radiance under a photo sky, 0 where the bake holds a ground; .w is filler.
    vec4 skyGround;
    FogParams fog;
    // sky_visibility.slang's SkyVisibilityGrid: three rows into the grid, then its edges and a cell's, 0 for no grid.
    std::array<vec4, 4> skyVisibility;
    // x: OxidANT's DebugView, y: how far the depth view reaches, z: the roughness up to which a surface mirrors.
    vec4 debugView;
};
}// namespace Kataglyphis::VulkanRendererInternals
