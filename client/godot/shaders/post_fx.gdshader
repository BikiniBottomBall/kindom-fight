// Cinderwatch 风格的后处理（2D 版）。
//
// 原版把「低分辨率渲染 → 移轴 → 调色 → Bayer 有序抖动量化」串成一条链，
// 这里压成一个单 pass 的 canvas_item 着色器：采样屏幕纹理，做同样的数学。
//
// 关键差别：原版有深度缓冲，移轴按深度算；2D 没有深度，所以用「屏幕纵向一条
// 清晰带」近似（focus_y / focus_band），这和真实移轴镜头的效果是同一回事。
//
// 所有 uniform 都可以在运行时改，post_fx.gd 的调参面板绑的就是这些。

shader_type canvas_item;
render_mode unshaded;

uniform sampler2D screen_tex : hint_screen_texture, filter_linear;

group_uniforms Grade;
// 曝光与对比度。contrast 围绕 0.5 做，不要拉太狠，RTS 容易丢暗部细节。
uniform float exposure = 1.0;
uniform float contrast = 1.0;
// 饱和度。原版是 0.92，压一点点让画面更"沉"。
uniform float saturation = 1.0;
// 分离调色：阴影乘冷色、高光乘暖色。这是 Cinderwatch 的招牌 ——
// 火光暖、暗部冷。两个都是"乘数"，1.0 表示不变。
uniform vec3 shadow_mul = vec3(1.0);
uniform vec3 highlight_mul = vec3(1.0);
uniform float shadow_reach = 0.35;
uniform float hl_start = 0.45;
// 暗部 lift：整体抬一点冷色，模拟原版在雾里的那种发灰的黑。
uniform vec3 lift = vec3(0.0);

group_uniforms Lens;
// 暗角：0 = 关，0.7 = 很重。原版 0.55。
uniform float vignette = 0.0;
// 移轴模糊半径（像素）。0 = 关。RTS 建议 0~2，再大就看不清边缘单位了。
uniform float dof_px = 0.0;
uniform float focus_y = 0.5;
uniform float focus_band = 0.2;

group_uniforms Texture;
// 胶片颗粒。量化前一层、量化后一层 —— 后面那层负责把色带打散。
uniform float grain = 0.0;
uniform float grain_post = 0.0;
// 调色板色阶数。原版 28。16 会非常粗，64 以上基本看不出。
uniform float levels = 255.0;
// 像素化倍率：1 = 关，2 = 半分辨率。你的美术已经是像素画，一般保持 1。
uniform float pixel = 1.0;
// 每帧变化的种子，给颗粒去相关用。
uniform float seed = 0.0;

// ---- 8×8 有序抖动（Bayer）。和原版 src/20-post.js 里的三个函数完全一致 ----
float bayer2(vec2 a) { a = floor(a); return fract(a.x / 2.0 + a.y * a.y * 0.75); }
float bayer4(vec2 a) { return bayer2(0.5 * a) * 0.25 + bayer2(a); }
float bayer8(vec2 a) { return bayer4(0.5 * a) * 0.25 + bayer2(a); }

float hash12(vec2 p) {
	vec3 p3 = fract(vec3(p.xyx) * 0.1031);
	p3 += dot(p3, p3.yzx + 33.33);
	return fract((p3.x + p3.y) * p3.z);
}

float smoothstep01(float e0, float e1, float x) {
	return smoothstep(e0, e1, x);
}

float coc(float y01) {
	float d = abs(y01 - focus_y);
	return clamp((d - focus_band) / max(1e-4, 0.5 - focus_band), 0.0, 1.0) * dof_px;
}

void fragment() {
	vec2 uv = SCREEN_UV;

	// ---- 像素化（可选）----
	if (pixel > 1.01) {
		vec2 res = 1.0 / SCREEN_PIXEL_SIZE;
		vec2 grid = max(res / pixel, vec2(1.0));
		uv = (floor(uv * grid) + 0.5) / grid;
	}

	// ---- 移轴：清晰带之外按距离模糊 ----
	vec3 c = texture(screen_tex, uv).rgb;
	float radius = coc(uv.y);
	if (radius > 0.25) {
		vec3 acc = c;
		float total = 1.0;
		// 12 个黄金角螺旋采样，够看出"糊"，又不至于把 900p 全屏拖垮。
		for (int i = 0; i < 12; i++) {
			float fi = (float(i) + 0.5) / 12.0;
			float ang = float(i) * 2.39996323;
			float r = sqrt(fi) * radius;
			vec2 off = vec2(cos(ang), sin(ang)) * r * SCREEN_PIXEL_SIZE;
			acc += texture(screen_tex, clamp(uv + off, vec2(0.001), vec2(0.999))).rgb;
			total += 1.0;
		}
		c = acc / total;
	}

	// ---- 曝光 / 对比度 ----
	c *= exposure;
	c = (c - 0.5) * contrast + 0.5;
	c = clamp(c, 0.0, 1.0);

	// ---- 饱和度 ----
	float lum = dot(c, vec3(0.2126, 0.7152, 0.0722));
	c = mix(vec3(lum), c, saturation);
	lum = clamp(dot(c, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);

	// ---- 分离调色 ----
	float s_mask = 1.0 - smoothstep(0.0, shadow_reach, lum);
	float h_mask = smoothstep(hl_start, 1.0, lum);
	c *= mix(vec3(1.0), shadow_mul, s_mask);
	c *= mix(vec3(1.0), highlight_mul, h_mask);

	// ---- 暗部 lift ----
	c += lift * (1.0 - smoothstep(0.0, 0.3, lum));

	// ---- 暗角 ----
	vec2 q = (SCREEN_UV - 0.5) * vec2(1.0, 0.92);
	float vig = smoothstep(0.9, 0.3, length(q) * 1.25);
	c *= mix(1.0 - vignette, 1.0, vig);

	c = clamp(c, 0.0, 1.0);

	// ---- 颗粒（量化前）----
	if (grain > 0.0) {
		c += (hash12(FRAGCOORD.xy + seed) - 0.5) * grain;
	}

	// ---- Bayer 有序抖动 + 量化：整条链里最关键的一步 ----
	if (levels < 254.5) {
		float b = bayer8(FRAGCOORD.xy);
		c = floor(clamp(c, 0.0, 1.0) * levels + b) / levels;
	}

	// ---- 颗粒（量化后）：把色带打散 ----
	if (grain_post > 0.0) {
		c += (hash12(FRAGCOORD.xy + seed * 1.7 + 13.0) - 0.5) * grain_post;
	}

	COLOR = vec4(clamp(c, 0.0, 1.0), 1.0);
}
