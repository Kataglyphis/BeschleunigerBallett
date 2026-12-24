import scene_types;
import rt_types;
import ambient_maps;
import cloud_shadow_map;
import layered_brdf;
import noise;
import path_integrator;
import punctual_light;
import punctual_lights;
import sun_disk;
import surface_lighting;
import trace_constants;
import traced_hit;

// No uniform twin: a device without non-uniform indexing gets no ray tracing (VulkanDevice.cpp).
export static const bool kUniformTextureIndex = false;

[vk::binding(sceneUBO_BINDING, 0)] ConstantBuffer<SceneUBO> sceneUBO;

[vk::binding(TLAS_BINDING, 1)] RaytracingAccelerationStructure TLAS;

[[vk::push_constant]] PushConstantRaytracing pc_ray;

// A shadow ray towards `direction`; true when anything lies within `tMax`. The shadow miss clears the payload.
bool occluded(float3 origin, float3 direction, float tMax)
{
    RayDesc shadowRay;
    shadowRay.Origin = origin;
    shadowRay.Direction = direction;
    shadowRay.TMin = TRACE_TMIN;
    shadowRay.TMax = tMax;
    bool shadowed = true;
    TraceRay(TLAS,
        RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_SKIP_CLOSEST_HIT_SHADER,
        0xFFu,
        0u, 0u, 1u,   // sbt offset, stride, miss index (shadow miss)
        shadowRay,
        shadowed);
    return shadowed;
}

// The share of the sun's disk `origin` sees, as in traced.slang: one ray for a hard sun, else five, more if they split.
float sun_share(float3 origin, float3 l)
{
    float tanRadius = sceneUBO.sunDisk.x;
    uint rays = sun_ray_count(tanRadius);
    float turn = (float(bayer_rank(DispatchRaysIndex().xy)) + 0.5) / 64.0;
    uint traced = 0u;
    uint lit = 0u;
    while (traced < rays && !sun_rays_agree(traced, lit))
    {
        float3 towards = tanRadius > 0.0 ? sun_disk_direction(l, tanRadius, sun_ray_point(traced, turn)) : l;
        lit += occluded(origin, towards, TRACE_TMAX) ? 0u : 1u;
        traced++;
    }
    return float(lit) / float(traced);
}

[shader("closesthit")]
void rchit_main(
    inout HitPayload payload,
    in BuiltInTriangleIntersectionAttributes attribs)
{
    // InstanceID() is the model's first-mesh index (ASManager::createTLAS); GeometryIndex() the mesh within it.
    TracedSurface s = traced_surface(InstanceID() + GeometryIndex(), PrimitiveIndex(), attribs.barycentrics,
        ObjectToWorld3x4(), WorldToObject3x4(), HitKind() == HIT_KIND_TRIANGLE_FRONT_FACE, WorldRayDirection());

    // The clouds' depth needs every primary hit's distance, an unlit one's too.
    payload.hit_t = RayTCurrent();
    payload.is_hit = 1.0;

    // KHR_materials_unlit: return before any lighting or shadow ray.
    if (s.unlit)
    {
        payload.hit_value = s.albedo;
        return;
    }

    float3 V = -WorldRayDirection();
    float3 N = s.normal;
    // Shadow rays leave the triangle's own plane, as the path tracer's do.
    float3 shadowOrigin = s.position + s.face_normal * TRACE_SURFACE_OFFSET;
    float3 L = normalize(-sceneUBO.dirLight.direction.xyz);
    float4 reflectance = hit_reflectance(s);
    // The fit once per hit, not once per light: the sun, every punctual light and the ambient share it.
    SurfaceLayers layers = s.layers;
    float2 energy = layers_toward(layers, N, V, s.roughness);

    payload.hit_value = float3(0.0);
    if (layers_face(layers, N, L))
    {
        // The clouds dim the sun at full strength, as the path tracer's sun_transmittance does.
        float3 sun = sceneUBO.dirLight.color.rgb * sceneUBO.dirLight.color.w
          * scene_cloud_transmittance(sceneUBO, s.position);
        // The disk's middle lights the surface; its points only decide how much of it, if it has any light, is seen.
        if (any(sun > 0.0))
        {
            payload.hit_value += sun_share(shadowOrigin, L)
              * layered_direct(N, V, L, s.albedo, s.metallic, s.roughness, reflectance, sun, energy, layers);
        }
    }

    // Each punctual light with its own shadow ray, which stops short of the light.
    uint punctualCount = punctual_light_count();
    for (uint i = 0u; i < punctualCount; i++)
    {
        PunctualLight light = fetch_punctual_light(i);
        PunctualIncidence incidence = punctual_incidence(light, s.position);
        if (incidence.attenuation <= 0.0 || !layers_face(layers, N, incidence.l))
            continue;
        if (occluded(shadowOrigin, incidence.l, incidence.distance * TRACE_LIGHT_SPAN))
            continue;
        payload.hit_value += layered_direct(N, V, incidence.l, s.albedo, s.metallic, s.roughness, reflectance,
            light.radiance * incidence.attenuation, energy, layers);
    }

    // As the raster passes add it: the sky lights what the sun cannot reach, as far as occlusion and the clouds let it.
    float skyAmbient = sceneUBO.dirLight.direction.w * s.occlusion * scene_cloud_ambient(sceneUBO, s.position, N);
    payload.hit_value += skyAmbient * scene_sky_ambient(sceneUBO, s.position, N, V, s.albedo, s.metallic,
        s.roughness, reflectance, energy, layers);

    // Emissive is added after shadowing: emitted light is not shadowed, but the coat lies over it.
    payload.hit_value += s.emissive * coat_transmission(layers);
}
