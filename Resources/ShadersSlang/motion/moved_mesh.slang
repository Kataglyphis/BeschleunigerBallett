import motion_picture;

// A mesh that moved by itself, at this frame's place and the last one's; OxidANT's motion.slang shades it.

// Hand-mirrored by PushConstantMotion.hpp.
struct PushConstantMotion
{
    float4x4 model;
    float4x4 last_model;
};
[[vk::push_constant]] PushConstantMotion pc_motion;

[vk::binding(0, 0)] ConstantBuffer<MotionFrame> motionFrame;

[shader("vertex")]
MotionVarying vs_main(float3 position : POSITION, float3 last_position : LASTPOSITION)
{
    MotionVarying o;
    o.svPosition = mul(motionFrame.view_proj, mul(pc_motion.model, float4(position, 1.0)));
    o.now = o.svPosition;
    o.last = mul(motionFrame.last_view_proj, mul(pc_motion.last_model, float4(last_position, 1.0)));
    return o;
}
