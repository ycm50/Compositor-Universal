#version 440

// One layer, sampled and faded by its opacity. The color is premultiplied here because the blend
// state is One / OneMinusSrcAlpha: the canvas then holds a premultiplied picture, which is what the
// reader turns back into straight alpha after the read-back.
layout(location = 0) in vec2 v_texcoord;

layout(binding = 1) uniform sampler2D layerTexture;

layout(std140, binding = 0) uniform LayerBlock
{
    float opacity;
};

layout(location = 0) out vec4 fragColor;

void main()
{
    vec4 color = texture(layerTexture, v_texcoord);
    float alpha = color.a * opacity;
    fragColor = vec4(color.rgb * alpha, alpha);
}
