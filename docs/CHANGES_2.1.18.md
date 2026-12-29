# GHM PhysBlood 2.1.18

Wet pools now follow the depth of the liquid. The surface normals move with the flow, and thin edges blend into the ground. Standard GMod gets depth-tested screen reflections. RTX Remix gets a revised wet surface for pools, slopes and wall streaks. FLESH and PHYSblood share wound and runoff events to reduce duplicate effects.

Regular GMod includes all 41 shaders. For GMod RTX, close the game and replace the Remix DLL and material folder together using the 2.1.18 RTX Remix ZIP. The droplet accelerator remains optional.

Run ghmpb_shader_check in regular GMod or ghmpb_remix_info in RTX. If the extra depth pass costs too much, use ghmpb_wet_ssr 0. For flickering reflections, try ghmpb_reflect_probes 0.
