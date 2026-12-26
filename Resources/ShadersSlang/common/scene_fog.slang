import fog;
import scene_types;

// The scene UBO's height fog and far air, before what a camera ray sees.

// What compute/fog_volume_pass.slang fills while something shadows the fog, else a texel that nothing reads.
[vk::binding(FOG_VOLUME_BINDING, 0)] Sampler3D fogVolume;

struct EngineFogVolume : IFogVolume
{
    // Explicit LOD, so ray generation, which has no derivatives, reads it too.
    float sunlit(float3 place)
    {
        return fogVolume.SampleLevel(place, 0.0).r;
    }
};

// The colour of what stands at `position`, as the camera sees it.
float3 through_fog(SceneUBO ubo, float3 color, float3 position)
{
    EngineFogVolume volume;
    return seen_at(volume, fog_unpack(ubo.fog), color, position);
}

// The sky's colour along `direction`, as the sky pass draws it.
float3 sky_through_fog(SceneUBO ubo, float3 color, float3 direction)
{
    EngineFogVolume volume;
    Fog fog = fog_unpack(ubo.fog);
    return fogged(volume, fog, color, fog.eye + direction * fog_sky_distance(fog));
}
