import denoise;
import hdr_safe;

// The denoiser's last step: what OxidANT's denoise_passes.slang found, on what each pixel shows, into the HDR picture.

// The first field of denoise_passes.slang's DenoiseFrame: the same buffer is bound here.
struct DenoiseShown
{
    uint4 size;
};

[vk::binding(0, 0)] ConstantBuffer<DenoiseShown> denoiseShown;
[vk::binding(1, 0)] StructuredBuffer<float4> denoiseTraced;
[vk::binding(4, 0)] StructuredBuffer<uint2> denoiseFrom;
[vk::binding(6, 0)] RWTexture2D<float4> image;

[shader("compute")]
[numthreads(8, 8, 1)]
void denoise_show_main(uint3 id : SV_DispatchThreadID)
{
    uint2 size = denoiseShown.size.xy;
    if (any(id.xy >= size))
        return;
    uint index = id.y * size.x + id.x;
    float3 light = denoise_unpack_light(denoiseFrom[index]).light;
    float3 shown = denoise_shown(denoiseTraced[index], denoiseTraced[index + size.x * size.y].rgb, light);
    image[id.xy] = float4(hdr_safe(shown), 1.0);
}
