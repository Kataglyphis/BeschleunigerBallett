import scene_types;
import ambient_maps;
import camera_ray;
import cloud_shadow_map;
import hdr_safe;
import layered_brdf;
import noise;
import path_integrator;
import punctual_light;
import punctual_lights;
import ray_cone;
import ray_traversal;
import scene_depth;
import scene_fog;
import sun_disk;
import surface_lighting;
import trace_constants;

// The ray-traced mode's shading, which the ray-tracing pipeline's stages and ray_traced_bvh.slang's compute pass share.

// The share of the sun's disk `origin` sees, as in traced.slang: one ray for a hard sun, else five, more if they split.
float sun_share<R : IShadowRays>(R rays, float tan_radius, uint2 pixel, float3 origin, float3 l)
{
    uint count = sun_ray_count(tan_radius);
    float turn = (float(bayer_rank(pixel)) + 0.5) / 64.0;
    uint traced = 0u;
    uint lit = 0u;
    while (traced < count && !sun_rays_agree(traced, lit))
    {
        TracedSegment towards;
        towards.origin = origin;
        towards.tmin = TRACE_TMIN;
        towards.direction = tan_radius > 0.0 ? sun_disk_direction(l, tan_radius, sun_ray_point(traced, turn)) : l;
        towards.tmax = TRACE_TMAX;
        lit += rays.any_hit(towards) ? 0u : 1u;
        traced++;
    }
    return float(lit) / float(traced);
}

// The light a hit sends back along the camera ray `rayDirection`, its shadow rays traced by `rays`.
float3 ray_traced_light<R : IShadowRays>(R rays, SceneUBO ubo, TracedSurface s, float3 rayDirection, uint2 pixel)
{
    // KHR_materials_unlit: return before any lighting or shadow ray.
    if (s.unlit)
        return s.albedo;

    float3 V = -rayDirection;
    float3 N = s.normal;
    // Shadow rays leave the triangle's own plane, as the path tracer's do.
    float3 shadowOrigin = s.position + s.face_normal * TRACE_SURFACE_OFFSET;
    float3 L = normalize(-ubo.dirLight.direction.xyz);
    float4 reflectance = hit_reflectance(s);
    // The fit once per hit, not once per light: the sun, every punctual light and the ambient share it.
    SurfaceLayers layers = s.layers;
    float2 energy = layers_toward(layers, N, V, s.roughness);

    float3 light = float3(0.0);
    if (layers_face(layers, N, L))
    {
        // The clouds dim the sun at full strength, as the path tracer's sun_transmittance does.
        float3 sun = ubo.dirLight.color.rgb * ubo.dirLight.color.w * scene_cloud_transmittance(ubo, s.position);
        // The disk's middle lights the surface; its points only decide how much of it, if it has any light, is seen.
        if (any(sun > 0.0))
        {
            light += sun_share(rays, ubo.sunDisk.x, pixel, shadowOrigin, L)
              * layered_direct(N, V, L, s.albedo, s.metallic, s.roughness, reflectance, sun, energy, layers);
        }
    }

    // Each punctual light with its own shadow ray, which stops short of the light.
    uint punctualCount = punctual_light_count();
    for (uint i = 0u; i < punctualCount; i++)
    {
        PunctualLight punctual = fetch_punctual_light(i);
        PunctualIncidence incidence = punctual_incidence(punctual, s.position);
        if (incidence.attenuation <= 0.0 || !layers_face(layers, N, incidence.l))
            continue;
        TracedSegment towards = { shadowOrigin, TRACE_TMIN, incidence.l, incidence.distance * TRACE_LIGHT_SPAN };
        if (rays.any_hit(towards))
            continue;
        light += layered_direct(N, V, incidence.l, s.albedo, s.metallic, s.roughness, reflectance,
            punctual.radiance * incidence.attenuation, energy, layers);
    }

    // As the raster passes add it: the sky lights what the sun cannot reach, as far as occlusion and the clouds let it.
    float skyAmbient = ubo.dirLight.direction.w * s.occlusion * scene_cloud_ambient(ubo, s.position, N);
    light += skyAmbient * scene_sky_ambient(ubo, s.position, N, V, s.albedo, s.metallic,
        s.roughness, reflectance, energy, layers);

    // Emissive is added after shadowing: emitted light is not shadowed, but the coat lies over it.
    return light + s.emissive * coat_transmission(layers);
}

// The cone of `ray`, the camera's through `at` in a frame of `size` pixels: a pixel, or less where a larger picture comes of it.
RayCone ray_traced_cone(GlobalUBO camera, SceneUBO ubo, CameraRay ray, float2 at, float2 size)
{
    return camera_cone(ray, camera_ray_through_pixel(clip_to_world(camera), at + float2(0.0, 1.0), size), exp2(ubo.screenOcclusion.w));
}

// One pixel of the traced picture, its alpha 1 where a ray hit, and its NDC depth for the clouds.
struct RayTracedPixel
{
    float4 color;
    float depth;
};

// `color` is the hit's light at `position`, or on a miss what the sky then covers: the sky brings its own fog.
RayTracedPixel ray_traced_pixel(GlobalUBO camera, SceneUBO ubo, float3 color, bool found, float3 position)
{
    RayTracedPixel pixel;
    // The far plane's on a miss, like a cleared depth buffer.
    pixel.depth = FAR_DEPTH;
    if (found)
    {
        color = through_fog(ubo, color, position);
        float4 clip = mul(camera.projection, mul(camera.view, float4(position, 1.0)));
        pixel.depth = clip.z / clip.w;
    }
    pixel.color = float4(hdr_safe(color), found ? 1.0 : 0.0);
    return pixel;
}
