# Generate optically balanced classic eye + clock icon (7-size ICO + 256px PNG + SVG).
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing -TypeDefinition @'
using System;
using System.IO;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Collections.Generic;

public static class RestCueBalancedIconGenerator {
    static Bitmap Draw(int size) {
        const int factor = 4;
        using (var large = new Bitmap(size * factor, size * factor, PixelFormat.Format32bppArgb)) {
            using (var g = Graphics.FromImage(large)) {
                g.SmoothingMode = SmoothingMode.AntiAlias;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                g.Clear(Color.Transparent);
                g.ScaleTransform(size * factor / 256f, size * factor / 256f);

                // Rounded squircle background (#279a8c -> #154f5e)
                using (var rounded = new GraphicsPath()) {
                    const float r = 56f;
                    const float d = r * 2f;
                    rounded.AddArc(8f, 8f, d, d, 180f, 90f);
                    rounded.AddArc(248f - d, 8f, d, d, 270f, 90f);
                    rounded.AddArc(248f - d, 248f - d, d, d, 0f, 90f);
                    rounded.AddArc(8f, 248f - d, d, d, 90f, 90f);
                    rounded.CloseFigure();
                    using (var bg = new LinearGradientBrush(new PointF(8f, 8f), new PointF(248f, 248f),
                        Color.FromArgb(39, 154, 140), Color.FromArgb(21, 79, 94))) {
                        g.FillPath(bg, rounded);
                    }
                }

                // Eye centered at x=128 (shifted right for clean horizontal optical balance)
                using (var eye = new GraphicsPath())
                using (var white = new SolidBrush(Color.FromArgb(246, 255, 252)))
                using (var pupil = new SolidBrush(Color.FromArgb(24, 99, 114)))
                using (var glint = new SolidBrush(Color.FromArgb(169, 240, 225)))
                using (var rim = new Pen(Color.FromArgb(23, 84, 99), 10f))
                using (var hands = new Pen(Color.FromArgb(27, 122, 124), 9f)) {
                    eye.AddBezier(56f, 116f, 91f, 68f, 165f, 68f, 200f, 116f);
                    eye.AddBezier(200f, 116f, 165f, 164f, 91f, 164f, 56f, 116f);
                    eye.CloseFigure();
                    g.FillPath(white, eye);
                    g.FillEllipse(pupil, 102f, 90f, 52f, 52f);
                    g.FillEllipse(glint, 112.5f, 99.5f, 15f, 15f);

                    // Compact balanced clock badge at (185, 174), r=34
                    g.FillEllipse(white, 151f, 140f, 68f, 68f);
                    g.DrawEllipse(rim, 151f, 140f, 68f, 68f);

                    hands.StartCap = LineCap.Round;
                    hands.EndCap = LineCap.Round;
                    hands.LineJoin = LineJoin.Round;
                    g.DrawLines(hands, new PointF[] {
                        new PointF(185f, 155f),
                        new PointF(185f, 174f),
                        new PointF(198f, 182.5f)
                    });
                }
            }
            var result = new Bitmap(size, size, PixelFormat.Format32bppArgb);
            using (var g = Graphics.FromImage(result)) {
                g.CompositingMode = CompositingMode.SourceCopy;
                g.InterpolationMode = InterpolationMode.HighQualityBicubic;
                g.PixelOffsetMode = PixelOffsetMode.HighQuality;
                g.DrawImage(large, new Rectangle(0, 0, size, size));
            }
            return result;
        }
    }

    public static void Generate(string directory) {
        Directory.CreateDirectory(directory);
        int[] sizes = { 16, 24, 32, 48, 64, 128, 256 };
        var images = new List<byte[]>();
        foreach (int size in sizes) {
            using (var bmp = Draw(size))
            using (var data = new MemoryStream()) {
                bmp.Save(data, ImageFormat.Png);
                images.Add(data.ToArray());
                if (size == 256) bmp.Save(Path.Combine(directory, "restcue.png"), ImageFormat.Png);
            }
        }
        using (var writer = new BinaryWriter(File.Create(Path.Combine(directory, "restcue.ico")))) {
            writer.Write((ushort)0);
            writer.Write((ushort)1);
            writer.Write((ushort)sizes.Length);
            uint offset = (uint)(6 + 16 * sizes.Length);
            for (int i = 0; i < sizes.Length; i++) {
                writer.Write((byte)(sizes[i] == 256 ? 0 : sizes[i]));
                writer.Write((byte)(sizes[i] == 256 ? 0 : sizes[i]));
                writer.Write((byte)0);
                writer.Write((byte)0);
                writer.Write((ushort)1);
                writer.Write((ushort)32);
                writer.Write((uint)images[i].Length);
                writer.Write(offset);
                offset += (uint)images[i].Length;
            }
            foreach (var data in images) writer.Write(data);
        }
    }
}
'@
$assets = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\assets'))
[RestCueBalancedIconGenerator]::Generate($assets)

$svg = @'
<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256" viewBox="0 0 256 256">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop stop-color="#279a8c"/>
      <stop offset="1" stop-color="#154f5e"/>
    </linearGradient>
  </defs>
  <rect x="8" y="8" width="240" height="240" rx="56" fill="url(#bg)"/>
  <path d="M56 116 C91 68 165 68 200 116 C165 164 91 164 56 116Z" fill="#f6fffc"/>
  <circle cx="128" cy="116" r="26" fill="#186372"/>
  <circle cx="120" cy="107" r="7.5" fill="#a9f0e1"/>
  <circle cx="185" cy="174" r="34" fill="#f6fffc" stroke="#175463" stroke-width="10"/>
  <path d="M185 155 V174 L198 182.5" fill="none" stroke="#1b7a7c" stroke-width="9" stroke-linecap="round" stroke-linejoin="round"/>
</svg>
'@
[IO.File]::WriteAllText((Join-Path $assets 'restcue.svg'), $svg, [System.Text.UTF8Encoding]::new($false))
Write-Output "Generated: $assets\restcue.ico (7 sizes), restcue.png, and restcue.svg"
