// Packs an RGB picture into NV12 (full range): 1.5 bytes per pixel to read back instead of 4.
// Upper 2/3 of the target: 4 luma values per pixel. Lower third: U0 V0 U1 V1. Byte order: B G R A.
sampler Src : register( s0 );
float4 Size : register( c0 );    // width, height, 1 = BT.709 / 0 = BT.601

float4 main( float2 uv : TEXCOORD0 ) : COLOR
{
	float3 K = Size.z > 0.5 ? float3( 0.2126, 0.7152, 0.0722 ) : float3( 0.299, 0.587, 0.114 );
	float2 inv = 1.0 / Size.xy;
	float px = floor( uv.x * Size.x * 0.25 ), py = floor( uv.y * Size.y * 1.5 );

	float2 a = float2( px * 4 + 0.5, py + 0.5 );
	float y0 = dot( tex2D( Src, a * inv ).rgb, K );
	float y1 = dot( tex2D( Src, ( a + float2( 1, 0 ) ) * inv ).rgb, K );
	float y2 = dot( tex2D( Src, ( a + float2( 2, 0 ) ) * inv ).rgb, K );
	float y3 = dot( tex2D( Src, ( a + float2( 3, 0 ) ) * inv ).rgb, K );

	float2 b = float2( px * 4 + 1, ( py - Size.y ) * 2 + 1 );
	float3 c0 = tex2D( Src, b * inv ).rgb, c1 = tex2D( Src, ( b + float2( 2, 0 ) ) * inv ).rgb;
	float2 s = 0.5 / ( 1 - float2( K.b, K.r ) );
	float2 uv0 = ( c0.br - dot( c0, K ) ) * s + 0.50196, uv1 = ( c1.br - dot( c1, K ) ) * s + 0.50196;

	return py < Size.y ? float4( y2, y1, y0, y3 ) : float4( uv1.x, uv0.y, uv0.x, uv1.y );
}
