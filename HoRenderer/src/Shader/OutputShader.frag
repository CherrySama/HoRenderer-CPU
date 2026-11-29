#version 330 core

out vec4 FragColor;
in vec2 TexCoord;

uniform sampler2D texPass0;

vec3 displayColor(vec3 radiance)
{
    vec3 c = max(radiance, vec3(0.0));
    vec3 linear = clamp((c * (2.51 * c + 0.03)) / (c * (2.43 * c + 0.59) + 0.14), 0.0, 1.0);
    return mix(1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055,
               12.92 * linear, lessThanEqual(linear, vec3(0.0031308)));
}

void main()
{
    FragColor = vec4(displayColor(texture(texPass0, TexCoord).rgb), 1.0);
}
