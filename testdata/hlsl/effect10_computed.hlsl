// compile: - fx_4_0
// compile: - fx_4_1
// error: - fx_5_0 fx_5_0 has no states computed from variables
// contains: technique10 Computed

float a = 1;
float4 v = {1, 2, 3, 4};
int i = 2;
uint u = 3;
bool on = true;
float2x4 wide;
row_major float4x4 rows;
float steps[3] = {5, 6, 7};

shared cbuffer Common { float4 tone; };
shared Texture2D shown : register(t2);

float4 First() : SV_Target { return tone * shown.Load(int3(0, 0, 0)); }
float4 Second() : SV_Target { return 1; }

PixelShader shaders[2] = {CompileShader(ps_4_0, First()), CompileShader(ps_4_0, Second())};

technique10 Computed
{
	pass Numbers
	{
		SetBlendState(NULL, v * a + tone, u | 1);
		SetDepthStencilState(NULL, i % 3);
	}
	pass Matrices
	{
		SetBlendState(NULL, mul(mul(v.xy, wide), rows) + wide[1], ~0);
		SetDepthStencilState(NULL, on && !(a > 2) ? u >> 1 : u << 2);
	}
	pass Places
	{
		SetPixelShader(shaders[i - 1]);
		SetBlendState(NULL, float4(steps[i], steps[u - 1] / 2, rows[1][i], normalize(v)[u]), 1);
	}
}
