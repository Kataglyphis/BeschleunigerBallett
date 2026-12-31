import rt_types;

// A shadow ray that misses everything means the point is lit.

[shader("miss")]
void shadow_rmiss_main(inout ShadowPayload payload)
{
    payload.found = false;
}