// compile: - fx_2_0
// not listed
// Values that the effect's runtime computes when a pass runs, from parameters, and elements of arrays that a number chooses.

int bones = 2;
int mode[3] = {1, 2, 3};
float4 tint = {1, 0.5, 0.25, 1};
row_major float2x2 turn = {1, 2, 3, 4};
bool blended = true;
static const float scale = 2;
float4x4 world;

float4 VS(float4 p : POSITION, uniform int count) : POSITION
{
	return mul(p, world) * count;
}

VertexShader shaders[3] = {compile vs_2_0 VS(1), compile vs_2_0 VS(2), compile vs_2_0 VS(3)};

technique Computed
{
	pass
	{
		CullMode = (mode[bones - 1]);
		AlphaBlendEnable = (blended && bones > 1);
		FogStart = (tint.y * scale + turn[1][0]);
		FogColor = (float4(tint.rgb * 0.5, 1));
		AlphaRef = (int(saturate(tint.x) * 255) % 16);
		PointSize = (bones == 2 ? sqrt(tint.x) : abs(-3));
		VertexShader = (shaders[bones - 1]);
		VertexShaderConstantF[4] = (tint * float4(1, 2, 3, 4));
	}
}
