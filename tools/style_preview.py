"""在 CPU 上预览 Cinderwatch 后处理的四档 Godot 内置预设。

安装依赖：python -m pip install numpy Pillow
默认运行：python tools/style_preview.py
自定义：python tools/style_preview.py --input "my shots/battle.png" --output-dir "out/my preview"

输出为四张原尺寸 PNG、一张 2×2 对比图和一张 1:1 中心裁切细节图。
按 off、retro_crisp（Godot 内置默认）、cinematic、cinderwatch 排列。

预览以静态 8 位 RGB 图片为输入，使用固定种子的 NumPy 颗粒近似 Godot
每帧变化的着色器 hash。若启用移轴或像素化，分别以高斯模糊和最近邻缩放
近似 Godot 的螺旋采样与线性屏幕采样。实时帧缓冲和 GPU 的取样、颜色精度
及 HUD 合成顺序都可能使实际画面有差异。
"""

import argparse
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_INPUT = ROOT / "docs" / "screenshots" / "battle.png"
DEFAULT_OUTPUT_DIR = ROOT / "out" / "style"
NOISE_SEED = 12345

# 与 client/godot/scripts/post_fx.gd 的 PRESETS 和 DEFAULT_PRESET 同步。
PRESETS = {
    "off": {
        "exposure": 1.0, "contrast": 1.0, "saturation": 1.0,
        "shadow_mul": (1.0, 1.0, 1.0), "highlight_mul": (1.0, 1.0, 1.0),
        "shadow_reach": 0.35, "hl_start": 0.45, "lift": (0.0, 0.0, 0.0),
        "vignette": 0.0, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.2,
        "grain": 0.0, "grain_post": 0.0, "levels": 255.0, "pixel": 1.0,
    },
    "retro_crisp": {
        "exposure": 1.02, "contrast": 1.10, "saturation": 0.95,
        "shadow_mul": (0.86, 0.94, 1.14), "highlight_mul": (1.12, 1.02, 0.88),
        "shadow_reach": 0.40, "hl_start": 0.50, "lift": (0.010, 0.016, 0.030),
        "vignette": 0.35, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.20,
        "grain": 0.012, "grain_post": 0.008, "levels": 32.0, "pixel": 1.0,
    },
    "cinematic": {
        "exposure": 0.94, "contrast": 1.22, "saturation": 0.88,
        "shadow_mul": (0.78, 0.90, 1.22), "highlight_mul": (1.20, 1.04, 0.82),
        "shadow_reach": 0.45, "hl_start": 0.42, "lift": (0.016, 0.024, 0.042),
        "vignette": 0.55, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.22,
        "grain": 0.022, "grain_post": 0.014, "levels": 24.0, "pixel": 1.0,
    },
    "cinderwatch": {
        "exposure": 0.86, "contrast": 1.34, "saturation": 0.80,
        "shadow_mul": (0.70, 0.86, 1.30), "highlight_mul": (1.28, 1.06, 0.76),
        "shadow_reach": 0.50, "hl_start": 0.38, "lift": (0.022, 0.032, 0.055),
        "vignette": 0.70, "dof_px": 0.0, "focus_y": 0.5, "focus_band": 0.18,
        "grain": 0.032, "grain_post": 0.020, "levels": 18.0, "pixel": 1.0,
    },
}

W_LUM = np.array([0.2126, 0.7152, 0.0722], dtype=np.float32)
BAYER8 = np.array([
    [0, 32, 8, 40, 2, 34, 10, 42],
    [48, 16, 56, 24, 50, 18, 58, 26],
    [12, 44, 4, 36, 14, 46, 6, 38],
    [60, 28, 52, 20, 62, 30, 54, 22],
    [3, 35, 11, 43, 1, 33, 9, 41],
    [51, 19, 59, 27, 49, 17, 57, 25],
    [15, 47, 7, 39, 13, 45, 5, 37],
    [63, 31, 55, 23, 61, 29, 53, 21],
], dtype=np.float32) / 64.0


def smoothstep(start, end, value):
    t = np.clip((value - start) / (end - start), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def render_preset(source, params):
    width, height = source.size
    u = (np.arange(width, dtype=np.float32) + 0.5) / width
    v = (np.arange(height, dtype=np.float32) + 0.5) / height

    # 先采样，再调色，与 post_fx.gdshader 的顺序一致。
    pixel = params["pixel"]
    if pixel > 1.01:
        size = (max(1, int(width / pixel)), max(1, int(height / pixel)))
        source = source.resize(size, Image.Resampling.NEAREST)
        source = source.resize((width, height), Image.Resampling.NEAREST)

    color = np.asarray(source, dtype=np.float32) / 255.0
    if params["dof_px"] > 0.0:
        band = params["focus_band"]
        distance = np.abs(v - params["focus_y"])
        blur_mix = np.clip((distance - band) / max(1e-4, 0.5 - band), 0.0, 1.0)
        blurred = source.filter(ImageFilter.GaussianBlur(params["dof_px"]))
        blur_color = np.asarray(blurred, dtype=np.float32) / 255.0
        color += (blur_color - color) * blur_mix[:, None, None]

    color *= params["exposure"]
    color = np.clip((color - 0.5) * params["contrast"] + 0.5, 0.0, 1.0)

    luminance = (color @ W_LUM)[..., None]
    color = luminance + (color - luminance) * params["saturation"]
    luminance = np.clip(color @ W_LUM, 0.0, 1.0)

    if params["shadow_reach"] > 0.0:
        shadow_mask = 1.0 - smoothstep(0.0, params["shadow_reach"], luminance)
        shadow_mul = np.asarray(params["shadow_mul"], dtype=np.float32)
        color *= 1.0 + (shadow_mul - 1.0) * shadow_mask[..., None]
    if params["hl_start"] < 1.0:
        highlight_mask = smoothstep(params["hl_start"], 1.0, luminance)
        highlight_mul = np.asarray(params["highlight_mul"], dtype=np.float32)
        color *= 1.0 + (highlight_mul - 1.0) * highlight_mask[..., None]
    lift = np.asarray(params["lift"], dtype=np.float32)
    color += lift * (1.0 - smoothstep(0.0, 0.3, luminance))[..., None]

    radius = np.hypot(u[None, :] - 0.5, (v[:, None] - 0.5) * 0.92) * 1.25
    vignette_mask = smoothstep(0.3, 0.9, radius)
    color *= 1.0 - params["vignette"] * vignette_mask[..., None]
    color = np.clip(color, 0.0, 1.0)

    rng = np.random.default_rng(NOISE_SEED)
    if params["grain"] > 0.0:
        noise = rng.random((height, width), dtype=np.float32) - 0.5
        color += noise[..., None] * params["grain"]

    levels = params["levels"]
    if levels < 254.5:
        bayer = BAYER8[np.arange(height)[:, None] % 8, np.arange(width) % 8]
        color = np.floor(np.clip(color, 0.0, 1.0) * levels + bayer[..., None]) / levels

    if params["grain_post"] > 0.0:
        noise = rng.random((height, width), dtype=np.float32) - 0.5
        color += noise[..., None] * params["grain_post"]

    pixels = np.rint(np.clip(color, 0.0, 1.0) * 255.0).astype(np.uint8)
    return Image.fromarray(pixels)


def write_previews(input_path, output_dir):
    preset_paths = {
        name: output_dir / f"{index}_{name}.png"
        for index, name in enumerate(PRESETS)
    }
    comparison_path = output_dir / "comparison.png"
    detail_path = output_dir / "detail_1to1.png"
    input_path = input_path.resolve()
    for path in (*preset_paths.values(), comparison_path, detail_path):
        if path.resolve() == input_path:
            raise OSError(f"输出路径与输入图片相同：{path}")

    with Image.open(input_path) as original:
        source = original.convert("RGB")
    # 统一输出为同一套 RGB 像素，避免只有 off 图带入源图的色彩描述。
    source.info.clear()

    width, height = source.size
    tile_width, tile_height = max(1, width // 2), max(1, height // 2)
    crop_width, crop_height = min(420, width), min(300, height)
    left, top = (width - crop_width) // 2, (height - crop_height) // 2
    crop_box = (left, top, left + crop_width, top + crop_height)
    comparison = Image.new("RGB", (tile_width * 2, tile_height * 2))
    detail = Image.new("RGB", (crop_width * len(PRESETS), crop_height))

    output_dir.mkdir(parents=True, exist_ok=True)
    print(f"输入 {input_path} ({width}×{height})")
    for index, (name, params) in enumerate(PRESETS.items()):
        panel = source if name == "off" else render_preset(source, params)
        panel.save(preset_paths[name])
        print(f"生成 {preset_paths[name]}")

        row, column = divmod(index, 2)
        thumbnail = panel.resize((tile_width, tile_height), Image.Resampling.LANCZOS)
        comparison.paste(thumbnail, (column * tile_width, row * tile_height))
        detail.paste(panel.crop(crop_box), (index * crop_width, 0))

    comparison.save(comparison_path)
    detail.save(detail_path)
    print(f"生成 {comparison_path} ({comparison.width}×{comparison.height})")
    print(f"生成 {detail_path} ({detail.width}×{detail.height})")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__,
        formatter_class=argparse.RawDescriptionHelpFormatter,
    )
    parser.add_argument(
        "--input", type=Path, default=DEFAULT_INPUT,
        help="输入图片（默认：仓库内 docs/screenshots/battle.png）",
    )
    parser.add_argument(
        "--output-dir", type=Path, default=DEFAULT_OUTPUT_DIR,
        help="输出目录（默认：仓库内 out/style）",
    )
    args = parser.parse_args()

    try:
        write_previews(args.input, args.output_dir)
    except OSError as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
