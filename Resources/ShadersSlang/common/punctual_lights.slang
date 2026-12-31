import shared_constants;
import layered_brdf;
import light_tiles;
import punctual_light;
import punctual_shadow;
import surface_lighting;
import transmission;

// Owns the punctual-light binding: row 0 holds the count in x, then punctual_light.slang's four rows per light.

[vk::binding(PUNCTUAL_LIGHTS_BINDING, 0)] StructuredBuffer<float4> punctualLights;

// One cube per shadowed light (layer = slot * 6 + face), each face a 90-degree perspective; a comparison sampler.
[vk::binding(PUNCTUAL_SHADOW_MAP_BINDING, 0)] SamplerCubeArrayShadow punctualShadowMaps;

// The raster frames' tile-light grid; only punctual_lighting reads it, so the traced modes never bind it.
[vk::binding(TILE_LIGHT_GRID_BINDING, 0)] StructuredBuffer<uint2> tileLightGrid;
[vk::binding(TILE_LIGHT_INDICES_BINDING, 0)] StructuredBuffer<uint> tileLightIndices;

uint punctual_light_count()
{
    return uint(punctualLights[0].x);
}

PunctualLight fetch_punctual_light(uint index)
{
    uint row = 1u + index * 4u;
    return unpack_punctual_light(
        punctualLights[row], punctualLights[row + 1u], punctualLights[row + 2u], punctualLights[row + 3u]);
}

// The light's fourth row: punctual_shadow.slang's slot and depth range.
PunctualShadow fetch_light_shadow(uint index)
{
    return unpack_punctual_shadow(punctualLights[1u + index * 4u + 3u]);
}

// This engine's cube array, one 2x2 hardware PCF tap of a light's cube.
struct CubeTaps : IPunctualShadowTaps
{
    int slot;

    // A cube has no border: every tap direction lands on a face, so none needs the cascades' range check.
    float lit(float3 d, float reference)
    {
        return punctualShadowMaps.SampleCmpLevelZero(float4(d, float(slot)), reference);
    }
};

// This engine's grid buffers behind light_tiles.slang's lookup.
struct SceneTileGrid : ITileLightGrid
{
    uint2 entry(uint tile)
    {
        return tileLightGrid[tile];
    }

    uint light(uint at)
    {
        return tileLightIndices[at];
    }
};

// The lights the fragment's tile lists (all while `tiles` is 0); one with a cube among `shadowCubes` is shadowed.
float3 punctual_lighting(float3 worldPos, float3 n, float3 v, float3 albedo, float metallic, float roughness,
    float4 reflectance, float2 energy, SurfaceLayers layers, uint shadowCubes, float2 fragCoord, uint2 tiles)
{
    float3 total = float3(0.0);
    SceneTileGrid grid;
    TileLights tile = tile_lights(grid, fragCoord, tiles.x, tiles.y, punctual_light_count());
    for (uint j = 0u; j < tile.count; j++)
    {
        uint i = tile_light_index(grid, tile, j);
        PunctualLight light = fetch_punctual_light(i);
        PunctualIncidence incidence = punctual_incidence(light, worldPos);
        if (incidence.attenuation <= 0.0 || !layers_face(layers, n, incidence.l))
            continue;
        float visibility = 1.0;
        PunctualShadow shadow = fetch_light_shadow(i);
        if (shadow.slot >= 0 && uint(shadow.slot) < shadowCubes)
        {
            uint width, height, cubes;
            punctualShadowMaps.GetDimensions(width, height, cubes);
            CubeTaps taps = { shadow.slot };
            float3 lit = goes_through(layers, n, incidence.l) ? -n : n;
            visibility =
                punctual_shadow_visibility(taps, shadow, light.position, worldPos, lit, incidence.l, float(width));
        }
        total += layered_direct(n, v, incidence.l, albedo, metallic, roughness, reflectance,
            light.radiance * incidence.attenuation * visibility, energy, layers);
    }
    return total;
}
