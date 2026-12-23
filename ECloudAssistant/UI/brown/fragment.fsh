#version 330 core
in  vec2 TexCord;
uniform sampler2D tex_y;
uniform sampler2D tex_u;
uniform sampler2D tex_v;

out vec4 fragColor;

void main()
{
    vec3 yuv;

    // 三平面都是 R8，Y 用全范围，UV 需要减去 0.5 的偏移
    yuv.x = texture(tex_y, TexCord).r;
    yuv.y = texture(tex_u, TexCord).r - 0.5;
    yuv.z = texture(tex_v, TexCord).r - 0.5;

    // BT.601 YUV -> RGB
    mat3 yuv2rgb = mat3(1.0,      1.0,       1.0,
                        0.0,     -0.39465,   2.03211,
                        1.13983, -0.58060,   0.0);

    fragColor = vec4(yuv2rgb * yuv, 1.0);
}
