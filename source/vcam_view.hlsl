// Live preview of the camera effect for the settings window and the picture-in-picture.
// It mirrors Processor::Run in recorder.h closely enough to tune the sliders by eye.
sampler Src : register( s0 );
float4 C0 : register( c0 );    // width, height, time, 1 = black and white
float4 C1 : register( c1 );    // noise, lines, chroma, vignette
float4 C2 : register( c2 );    // fade, jitter, softness, glitch
float4 C3 : register( c3 );    // brightness offset, contrast factor, saturation factor, exposure gain

float rand( float2 p ) { return frac( sin( dot( p, float2( 12.9898, 78.233 ) ) ) * 43758.5453 ); }

float4 main( float2 uv : TEXCOORD0 ) : COLOR
{
	const float3 K = float3( 0.2126, 0.7152, 0.0722 );
	float row = floor( uv.y * C0.y );
	float t = C0.z;
	float2 px = 1.0 / C0.xy;

	// interference: comes in bursts, more often and stronger with a higher slider
	float period = lerp( 7, 1.6, C2.w );
	float n = floor( t / period ), ph = frac( t / period );
	float on = step( 0.01, C2.w ) * step( ph, 0.08 + 0.2 * C2.w );
	float hard = on * step( 0.5, C2.w );
	float y = frac( uv.y + hard * C2.w * ( 0.3 - ph ) );
	float band = on * step( frac( uv.y - rand( float2( n, 3 ) ) - ph * 2 ), 0.05 );

	float r = rand( float2( row, frac( t ) ) );
	float sh = ( sin( uv.y * 15 + t * 3.1 ) * 0.9 + ( r - 0.5 ) * 1.3 ) * C2.y + band * ( r * 0.6 + 0.4 ) * ( 14 + 70 * C2.w ) + hard * sin( uv.y * 36 + t * 40 ) * 9 * C2.w;
	float2 p = float2( uv.x + sh / 1280, y );

	float3 c = tex2D( Src, p ).rgb;
	float3 s = tex2D( Src, p + float2( 1.5 * px.x, 0 ) ).rgb + tex2D( Src, p - float2( 1.5 * px.x, 0 ) ).rgb;
	float w = C1.z / 180;
	float3 q = ( tex2D( Src, p - float2( w * 1.6, 0 ) ).rgb + tex2D( Src, p - float2( w * 0.6, 0 ) ).rgb + tex2D( Src, p + float2( w * 0.4, 0 ) ).rgb ) / 3;

	float v = lerp( dot( c, K ), dot( s, K ) * 0.5, C2.z * 0.66 );
	float3 col = q - dot( q, K );

	v = max( 0, ( v * C3.w - 0.5 ) * C3.y + 0.5 + C3.x );
	v = min( v, 0.8 + ( v - 0.8 ) * 0.4 );
	v = saturate( v );
	v = lerp( v, v * v * ( 3 - 2 * v ), 0.35 * C2.x );
	v = v * ( 1 - 0.07 * C2.x ) + 0.055 * C2.x;

	float2 d = uv * 2 - 1;
	v *= 1 - dot( d, d ) * 0.235 * C1.w;
	v *= 1 - step( 0.5, frac( row * 0.5 ) ) * 0.18 * C1.y;
	v += ( rand( uv + frac( t * 0.37 ) ) - 0.5 ) * ( C1.x * 0.22 + band * 0.5 ) * ( 1.3 - v );

	col *= C3.z * ( 1 - 0.38 * C2.x ) * ( 1 - C0.w ) * ( 1 - hard * step( 0.5, frac( t * 7 ) ) );
	return float4( saturate( v + col ), 1 );
}
