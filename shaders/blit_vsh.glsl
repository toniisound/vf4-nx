#version 460
// vf4-nx M1: one triangle over the whole viewport; vUV 0..1 over the picture.
layout(location = 0) out vec2 vUV;
void main()
{
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUV = vec2(p.x, 1.0 - p.y);          // the picture's row 0 at the top (NDC +1 is up here)
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
