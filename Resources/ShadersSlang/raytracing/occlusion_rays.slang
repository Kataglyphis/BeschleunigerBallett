import scene_types;
import alpha_test;
import blend_chance;
import fullscreen;
import trace_constants;
import traced_occlusion;

// No twins: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;
export static const bool kDrawTextureSet = false;

// The rays of OxidANT's traced_occlusion.slang over the G-buffer's depth, SPIR-V only; its occlusion_passes.slang follows.

[vk::binding(globalUBO_BINDING, 0)] ConstantBuffer<GlobalUBO> globalUBO;
[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

// occlusion_passes.slang's set, with the scene that only the rays ask.
[vk::binding(0, 1)] ConstantBuffer<OcclusionFrame> occlusionFrame;
[vk::binding(1, 1)] DepthTexture2D occlusionDepth;
[vk::binding(2, 1)] RWStructuredBuffer<uint2> occlusionFound;
[vk::binding(7, 1)] RaytracingAccelerationStructure TLAS;

RayDesc occlusion_ray(float3 origin, float3 direction, float reach)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = TRACE_TMIN;
    ray.TMax = reach;
    return ray;
}

// A BLEND surface stops these rays like a solid one, as in the shadow maps.
struct EngineOcclusionScene : IOcclusionScene
{
    bool blocked(float3 origin, float3 direction, float reach)
    {
        RayQuery<0> query;
        query.TraceRayInline(TLAS, RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH, 0xFFu, occlusion_ray(origin, direction, reach));
        commit_unmasked_candidates(query, MEETS_EVERY_BLEND);
        return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT;
    }
    float nearest(float3 origin, float3 direction, float reach)
    {
        RayQuery<0> query;
        query.TraceRayInline(TLAS, 0, 0xFFu, occlusion_ray(origin, direction, reach));
        commit_unmasked_candidates(query, MEETS_EVERY_BLEND);
        return query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : reach;
    }
};

struct DrawnDepth : IGtaoDepth
{
    float depth(int2 texel)
    {
        if (any(texel < 0) || any(texel >= int2(occlusionFrame.view.size.xy)))
            return GTAO_NO_TEXEL;
        return occlusionDepth.Load(int3(texel, 0));
    }
    // Through the frame's own jitter, or a ray would start half a pixel beside its surface.
    float3 position(int2 texel, float depth)
    {
        float2 ndc = fullscreen_uv_to_ndc((float2(texel) + 0.5) / float2(occlusionFrame.view.size.xy));
        float4 at = mul(clip_to_world(globalUBO), float4(ndc, depth, 1.0));
        return at.xyz / at.w;
    }
};

[shader("compute")]
[numthreads(8, 8, 1)]
void occlusion_rays_main(uint3 id : SV_DispatchThreadID)
{
    uint2 size = occlusionFrame.view.size.xy;
    if (any(id.xy >= size))
        return;
    EngineOcclusionScene scene;
    DrawnDepth depths;
    occlusionFound[id.y * size.x + id.x] =
        occlusion_found(scene, depths, occlusionFrame, sceneUBO.cam_pos.xyz, int2(id.xy));
}
