# TriMatrix

English | [简体中文](README.zh-CN.md)

**TriMatrix** is an interactive 3×3 color matrix OpenFX plugin for **DaVinci Resolve**. Instead of typing nine numbers into an RGB Mixer, you drag the **R / G / B** vertices of a symmetric equilateral triangle parked beside the Viewer and watch the image and scopes update in real time.

![TriMatrix OpenFX Overlay in DaVinci Resolve](docs/preview.jpg)

## Why TriMatrix?

- **Visual, space-independent triangle control**: Dragging an equilateral triangle is symmetric across R, G, and B (no squashed blue corner like a CIE xy diagram). The widget defaults to the **off-canvas margin to the right of the video frame** so it stays out of the way of your picture.
- **RGB Mixer luminance behavior by construction**: Every solved 3×3 matrix has **row sums locked to `1.0`**, so neutral grays and white balance never shift — identical to Resolve's RGB Mixer with *Preserve Luminance* enabled.
- **Optional Strict Luma Lock (CIE Y)**: One toggle projects the matrix onto the constant-luminance 3×3 subspace of the selected input gamut while still keeping row sums at `1.0`.
- **Linear-light color management**: Input/output gamut (14 gamuts) and transfer curves (16 curves, referencing [OpenDRT](https://github.com/jedypod/open-display-transform)) decode to linear light, apply the triangle matrix internally in **ACEScg (AP1)** for consistent ergonomics across all camera gamuts, and re-encode cleanly afterward.
- **Pure 3×3 kernel**: Zero spatial awareness (`setNoSpatialAwareness(true)`), so Resolve can bake the node directly into a **3D LUT**, and the live 9-number readout in the Inspector can be copied straight into Resolve's RGB Mixer or a DCTL.

> **Platform status**: Currently built and tested on **macOS Apple Silicon (`arm64`) + DaVinci Resolve (Metal)**. Windows, Linux, and Baselight have not been tested.

---

## Install

### Option 1: Prebuilt Release (macOS Apple Silicon)

1. Download `TriMatrix-v1.0.0-macos-arm64.zip` from [Releases](https://github.com/UltraBlur/TriMatrix/releases) and unzip it.
2. Copy the bundle to `/Library/OFX/Plugins/` and clear macOS quarantine (required for unsigned open-source OFX bundles):

```bash
sudo rm -rf "/Library/OFX/Plugins/TriMatrix.ofx.bundle"
sudo cp -fr TriMatrix.ofx.bundle /Library/OFX/Plugins/
sudo xattr -dr com.apple.quarantine "/Library/OFX/Plugins/TriMatrix.ofx.bundle"
```

3. Restart DaVinci Resolve. You will find **TriMatrix** under **OpenFX → TriMatrix**.

### Option 2: Build from Source

Requires Xcode Command Line Tools and DaVinci Resolve installed (uses Resolve's bundled OpenFX 1.4 SDK — no CMake or third-party dependencies).

```bash
git clone https://github.com/UltraBlur/TriMatrix.git
cd TriMatrix
make
make check
sudo cp -fr TriMatrix.ofx.bundle /Library/OFX/Plugins/
```

---

## How to Use (Quick Start)

1. **Add the node**: On DaVinci Resolve's **Color** page, drag **TriMatrix** (`OpenFX → TriMatrix`) onto a node.
2. **Match your input space**: Open **Color Management** in the Inspector and set **Input Gamut** and **Input Transfer** to match your timeline or clip (defaults to `DaVinci Wide Gamut` / `DaVinci Intermediate`). Keep Output on `Same as Input` to use it as a transparent creative matrix node.
3. **Turn on `OpenFX Overlay` (Required to see & drag the triangle)**:
   - Click the small overlay mode dropdown at the **bottom-left of the Viewer** (next to the on-screen controls icon) and select **`OpenFX Overlay`**.
   - The triangle appears on a translucent gray backdrop in the **margin to the right of the video frame** so it stays off your image. If the frame fills the Viewer edge-to-edge, zoom the Viewer out slightly (e.g. `75%–85%`) or drag the gray backdrop to reposition it anywhere.
4. **Drag to grade**: Pull the **R / G / B** handles directly while watching the image and scopes update live. Use **Target (Creative)** for direct primary pushing, or **Source (Inverse)** for inverse correction. Toggle **Strict Luma Lock** if you also want saturated colors to hold constant CIE Y luminance.

### Shortcuts on the Triangle

| Action | Effect |
| :--- | :--- |
| Drag `R` / `G` / `B` handle | Move primary freely (updates Viewer & Scopes live) |
| `Shift` + Drag | Radial saturation lock (cyan guide rail) |
| `Option` + Drag | Circular hue lock (purple guide arc) |
| `Cmd` + Drag | Fine precision (0.15× sensitivity) |
| Double-click a handle | Reset that single primary |
| `Esc` while dragging | Cancel current drag |
| Drag disc background | Reposition the widget anywhere (inside or outside frame) |

---

## Supported Gamuts & Transfer Functions

- **14 Gamuts**: DaVinci Wide Gamut, ACES 2065-1 (AP0), ACEScg (AP1), ARRI Wide Gamut 3 & 4, REDWideGamutRGB, Sony S-Gamut3 & S-Gamut3.Cine, Panasonic V-Gamut, FilmLight E-Gamut, Rec.2020, P3-D65, Rec.709 / sRGB, CIE XYZ (D65).
- **16 Transfer Curves**: Linear, DaVinci Intermediate, ACEScct, ARRI LogC3 (EI 800), ARRI LogC4, Sony S-Log3, RED Log3G10, Panasonic V-Log, FilmLight T-Log, Fuji F-Log2, Apple Log, Gamma 2.2, Gamma 2.4, sRGB, ST.2084 PQ, HLG.

---

## How the Math Works

Given the reference equilateral triangle $\mathbf{V}_0$ centered at the white point $(0,0)$ and the user-adjusted triangle $\mathbf{V}'_{\text{raw}}$, TriMatrix solves white-point normalization weights $\mathbf{s}' = (\mathbf{V}'_{\text{raw}})^{-1}[0,0,3]^T$, scales columns $\mathbf{V}' = \mathbf{V}'_{\text{raw}}\,\mathrm{diag}(\mathbf{s}')$, and computes:

- **Target (Creative)**: $\mathbf{T} = \mathbf{V}_0^{-1}\mathbf{V}'$
- **Source (Inverse)**: $\mathbf{T} = (\mathbf{V}')^{-1}\mathbf{V}_0$

Both modes satisfy $\mathbf{T}\mathbf{1} = \mathbf{1}$ (every row sums to 1). Enabling **Strict Luma Lock** applies the pure 3×3 projection $\mathbf{T}_{\text{lp}} = \mathbf{T} - \mathbf{1}(\mathbf{y}_0^T\mathbf{T} - \mathbf{y}_0^T)$, keeping both $\mathbf{T}_{\text{lp}}\mathbf{1} = \mathbf{1}$ and $\mathbf{y}_0^T\mathbf{T}_{\text{lp}} = \mathbf{y}_0^T$.

---

## Credits & License

- Input/output gamut and transfer-function conventions reference [OpenDRT](https://github.com/jedypod/open-display-transform) by Jed Smith.
- Released under the [MIT License](LICENSE).
