#version 440

// A full screen triangle pair: the vertex data is the quad in clip space with its texture
// coordinates, so the layer's own pixels are sampled straight across.
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 texcoord;

layout(location = 0) out vec2 v_texcoord;

void main()
{
    v_texcoord = texcoord;
    gl_Position = vec4(position, 0.0, 1.0);
}
