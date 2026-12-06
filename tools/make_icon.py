"""从 icon.png 生成 Jmark 的多格式应用图标。

输出：
  src/app.ico            —— Windows 可执行文件图标（多分辨率）
  build/icon-preview/    —— 各尺寸预览，便于人工检查清晰度

处理要点：
  * 源图是满幅圆角方块，裁透明边几乎无效果，因此不做裁边；
  * 小尺寸（<= 32px）细节会被压没，先做对比度/饱和度增强再锐化，
    并把圆角外的一点点留白吃掉（轻微内收），让文档主体在小图标里更醒目；
  * 256px 用 PNG 压缩帧（Vista+ 支持），48 及以下用 BMP，兼容性最好。

用法：
  python tools/make_icon.py            # 使用项目根目录的 icon.png
  python tools/make_icon.py path/to/icon.png
"""
import os
import sys

try:
    from PIL import Image, ImageEnhance, ImageFilter
except ImportError:
    print("需要 Pillow：pip install Pillow")
    sys.exit(1)

ICO_SIZES = [16, 20, 24, 32, 40, 48, 64, 96, 128, 256]
# 小于该尺寸视为“小图标”，需要额外增强
SMALL_MAX = 40
# 小图标轻微内收比例：把圆角外的透明/低对比区域吃掉一点，放大主体
SMALL_INSET = 0.06


def load_square(source: Image.Image, size: int = 1024) -> Image.Image:
    """统一成正方形基准图（源图本身就是正方形，这里只做兜底）。"""
    img = source.convert("RGBA")
    if img.width != img.height:
        side = max(img.width, img.height)
        square = Image.new("RGBA", (side, side), (0, 0, 0, 0))
        square.paste(img, ((side - img.width) // 2, (side - img.height) // 2))
        img = square
    if img.size != (size, size):
        img = img.resize((size, size), Image.LANCZOS)
    return img


def boost_alpha(img: Image.Image, factor: float) -> Image.Image:
    """提高 alpha 对比：让半透明的抗锯齿边缘更实，避免小图标整体发灰。"""
    r, g, b, a = img.split()
    a = a.point(lambda v: min(255, int(v * factor)))
    return Image.merge("RGBA", (r, g, b, a))


def make_frame(base: Image.Image, size: int) -> Image.Image:
    """生成指定尺寸的一帧，按尺寸大小选用不同的增强策略。"""
    src = base

    if size <= SMALL_MAX:
        # 轻微内收：裁掉一圈外缘，主体在小图标里更饱满
        inset = int(base.width * SMALL_INSET)
        src = base.crop((inset, inset, base.width - inset, base.height - inset))

    out = src.resize((size, size), Image.LANCZOS)

    if size <= SMALL_MAX:
        # 小图标：先增强对比与饱和度，再锐化，最后压实 alpha
        out = ImageEnhance.Contrast(out).enhance(1.18)
        out = ImageEnhance.Color(out).enhance(1.12)
        out = out.filter(ImageFilter.UnsharpMask(radius=0.9, percent=95, threshold=1))
        out = boost_alpha(out, 1.25)
    elif size <= 96:
        out = ImageEnhance.Contrast(out).enhance(1.05)
        out = out.filter(ImageFilter.UnsharpMask(radius=0.7, percent=45, threshold=2))

    return out


def build_ico(base: Image.Image, out_path: str, sizes=None):
    sizes = sizes or ICO_SIZES
    frames = [make_frame(base, s) for s in sizes]
    # Pillow 用最后一个尺寸 + append_images 其它帧写多尺寸 ICO
    largest, others = frames[-1], frames[:-1]
    largest.save(
        out_path,
        format="ICO",
        sizes=[(f.width, f.height) for f in frames],
        append_images=others,
    )
    return sizes


def export_previews(base: Image.Image, out_dir: str, sizes=None):
    sizes = sizes or [16, 24, 32, 48, 256]
    os.makedirs(out_dir, exist_ok=True)
    written = []
    for s in sizes:
        p = os.path.join(out_dir, f"icon-{s}.png")
        make_frame(base, s).save(p, format="PNG")
        written.append((p, s))
    return written


def export_png_for_app(base: Image.Image, out_dir: str):
    """给前端标题栏 / 关于页用的 PNG（macOS/Linux 与网页通用）。"""
    os.makedirs(out_dir, exist_ok=True)
    written = []
    for s in [32, 64, 128, 256]:
        p = os.path.join(out_dir, f"jmark-{s}.png")
        make_frame(base, s).save(p, format="PNG")
        written.append((p, s))
    return written


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, "icon.png")
    if not os.path.isfile(src):
        print(f"找不到源图：{src}")
        sys.exit(1)

    source = Image.open(src)
    print(f"源图：{src}  {source.width}x{source.height}  {source.mode}")

    base = load_square(source, 1024)

    out_ico = os.path.join(root, "src", "app.ico")
    os.makedirs(os.path.dirname(out_ico), exist_ok=True)
    sizes = build_ico(base, out_ico)
    kb = os.path.getsize(out_ico) / 1024
    print(f"生成 {out_ico}  {kb:.1f} KB")
    print("  尺寸：" + ", ".join(str(s) for s in sizes))

    for p, s in export_previews(base, os.path.join(root, "build", "icon-preview")):
        print(f"  预览 {s:>3}px  {p}")

    app_pngs = export_png_for_app(base, os.path.join(root, "frontend", "assets"))
    print("前端图标：")
    for p, s in app_pngs:
        print(f"  {s:>3}px  {os.path.relpath(p, root)}")


if __name__ == "__main__":
    main()
