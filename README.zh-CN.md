# TriMatrix

[English](README.md) | 简体中文

**TriMatrix** 是一个面向 **DaVinci Resolve（达芬奇）** 的交互式 3×3 色彩矩阵 OpenFX 插件。你不需要在 RGB Mixer 里手敲 9 个数字，直接在 Viewer 旁边的等边三角形上拖动 **R / G / B** 三个顶点，就能实时调整原色矩阵并同步观察画面与示波器。

![TriMatrix 在 DaVinci Resolve 中的交互效果](docs/preview.jpg)

## 核心特点

- **空间无关的等边三角形交互**：三原色完全对称，没有 CIE xy 色度图中绿色过大、蓝色挤在角落的手感问题。控件默认停靠在 **Viewer 画面右侧的画外空白区**，不遮挡画面。
- **天然等价 RGB Mixer 亮度保持**：解算出的 3×3 矩阵**每行之和严格等于 `1.0`**，中性灰阶和白平衡绝对不动，与达芬奇原生 RGB Mixer 勾选 *Preserve Luminance* 一致。
- **可选 Strict Luma Lock（严格 CIE Y 保亮）**：勾选后通过纯 3×3 投影同时锁死当前色域的 CIE Y 亮度权重，行和仍保持 `1.0`。
- **线性光输入/输出色彩转换**：内置 14 种色域与 16 种传输曲线（参考 [OpenDRT](https://github.com/jedypod/open-display-transform)），先在线性光下统一转入 **ACEScg (AP1)** 执行三角形矩阵（不同摄影机色域下手感完全一致），再无损转回输出编码。
- **纯 3×3 像素级内核**：无空间邻域依赖，支持达芬奇原生 **Generate LUT** 直接烘焙 3D LUT；Inspector 面板实时显示 9 个矩阵系数，可直接抄录进 RGB Mixer 或 DCTL。

> **支持范围说明**：目前仅在 **macOS Apple Silicon (`arm64`) + DaVinci Resolve (Metal)** 上编译并实测，暂未测试 Windows、Linux 或 Baselight。

---

## 安装方式

### 方式一：直接下载预编译包（macOS Apple Silicon）

1. 从 [Releases](https://github.com/UltraBlur/TriMatrix/releases) 下载 `TriMatrix-v1.0.0-macos-arm64.zip` 并解压。
2. 复制到 `/Library/OFX/Plugins/`，并移除 macOS 下载隔离属性（开源未公证的 OFX 插件需要这一步，否则达芬奇会拦截加载）：

```bash
sudo rm -rf "/Library/OFX/Plugins/TriMatrix.ofx.bundle"
sudo cp -fr TriMatrix.ofx.bundle /Library/OFX/Plugins/
sudo xattr -dr com.apple.quarantine "/Library/OFX/Plugins/TriMatrix.ofx.bundle"
```

3. 重启 DaVinci Resolve，在 **OpenFX → TriMatrix** 中即可找到插件。

### 方式二：从源码编译

需要已安装 Xcode Command Line Tools 与 DaVinci Resolve（直接复用达芬奇自带的 OpenFX 1.4 SDK，零外部依赖，不需要 CMake）：

```bash
git clone https://github.com/UltraBlur/TriMatrix.git
cd TriMatrix
make
make check
sudo cp -fr TriMatrix.ofx.bundle /Library/OFX/Plugins/
```

---

## 快速上手（怎么用）

1. **挂载插件**：在达芬奇 **Color（调色）** 页右侧 Effects 库搜索 **TriMatrix**，拖到节点上。
2. **设置输入色彩空间**：在右侧参数面板展开 **Color Management**，将 **Input Gamut** 与 **Input Transfer** 设为当前时间线或素材的色彩空间（默认 `DaVinci Wide Gamut` / `DaVinci Intermediate`）；Output 保持 `Same as Input` 即可作为透明调色节点。
3. **开启 `OpenFX Overlay`（关键一步，否则看不到三角形）**：
   - 点击 **Viewer（检视器）左下角** 的画面叠加控件下拉菜单，切换为 **`OpenFX Overlay`**。
   - 带有半透明灰底的等边三角形默认停靠在**画面右侧画外区**，不遮挡画面。如果当前画面铺满 Viewer，滚轮稍微缩小一点（如 `75%–85%`）即可完整露出，也可以按住灰底空白处把它拖到任意位置。
4. **拖拽调色**：直接拖动 **R / G / B** 三个顶点，画面与示波器会实时跟随变化。默认 **Target (Creative)** 为所见即所得创意映射，**Source (Inverse)** 为逆向校色；勾选 **Strict Luma Lock** 可额外锁死彩色的物理亮度（CIE Y）。

### 交互快捷键

| 操作 | 效果 |
| :--- | :--- |
| 拖动 `R` / `G` / `B` 顶点 | 自由调整原色，画面与示波器实时联动 |
| `Shift` + 拖动 | 径向锁定饱和度（青色导轨） |
| `Option` + 拖动 | 圆弧锁定色相（紫色导轨） |
| `Cmd` + 拖动 | 精细微调（0.15× 灵敏度） |
| 双击单个顶点 | 单独复位该原色 |
| 拖动中按 `Esc` | 取消本次拖动 |
| 拖动圆盘空白处 | 自由移动控件位置（画外/画内均可） |

---

## 支持的色域与传输曲线

- **14 种色域**：DaVinci Wide Gamut、ACES 2065-1 (AP0)、ACEScg (AP1)、ARRI Wide Gamut 3 / 4、REDWideGamutRGB、Sony S-Gamut3 / S-Gamut3.Cine、Panasonic V-Gamut、FilmLight E-Gamut、Rec.2020、P3-D65、Rec.709 / sRGB、CIE XYZ (D65)。
- **16 种曲线**：Linear、DaVinci Intermediate、ACEScct、ARRI LogC3 (EI 800)、ARRI LogC4、Sony S-Log3、RED Log3G10、Panasonic V-Log、FilmLight T-Log、Fuji F-Log2、Apple Log、Gamma 2.2、Gamma 2.4、sRGB、ST.2084 PQ、HLG。

---

## 致谢与协议

- 输入/输出色域与 Log 曲线定义参考了 Jed Smith 的 [OpenDRT](https://github.com/jedypod/open-display-transform)。
- 本项目基于 [MIT License](LICENSE) 开源。
