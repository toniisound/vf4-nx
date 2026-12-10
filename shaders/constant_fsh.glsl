#version 460
// vf4-nx: upstream's runtime/host/shaders/constant.frag for deko3d (uam, GLSL 460): no descriptor sets,
// bindings per stage, gl_VertexID; NDC_Y is the sign of y in NDC for the top of the target.
#define NDC_Y 1.0
// One colour: the shadow's scale (multiplied into the target by the
// blend), or nothing at all for the stencil-only passes
layout(location = 0) out vec4 o_col;
layout(std140, binding = 0) uniform FU {
    vec4 col;
} fu;

void main()
{
    o_col = fu.col;
}
