# Fixed (2027-01-02, the sun test sees a path tracer without the sun)

- `PathTracingRespondsToTheDirectionalLight` passed with a path tracer blind to the sun, because the ground under a photo sky
  follows the sun by itself. Its limit rises from 0.005 to 0.3, between the 0.027 of such a fault and the normal 0.748.
