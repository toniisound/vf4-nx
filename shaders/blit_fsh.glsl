#version 460
// vf4-nx M1: the game's software picture (RGBA8), scaled.
layout(location = 0) in vec2 vUV;
layout(location = 0) out vec4 outColor;
layout(binding = 0) uniform sampler2D tex;
void main()
{
    outColor = vec4(texture(tex, vUV).rgb, 1.0);
}
