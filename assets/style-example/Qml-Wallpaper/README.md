# Qml-Wallpaper · 壁纸

适用于 ULin Hub 桌面版，界面契约版本 3。将风格包解压到客户端的 `extensions/style-pack-manager/packs/Qml-Wallpaper/`，确保 `pack.json` 位于该目录下。在风格包管理器中选择并应用即可。切回默认界面也通过管理器完成。

## 1.2.1 轮次导航

会话栏旁留出轮次导航空间，刻度加细衬边以适应不同壁纸。两轮起显示，垂直居中。悬停预览问答，点击跳转。导航逻辑由客户端的 `basic/chat/TurnStrip.qml` 提供。

## 界面

以客户端默认界面为基础，覆盖 `skin/window/Backdrop.qml` 和 `skin/chat/TurnStripMark.qml`。窗口的圆角裁剪由 `Main.qml` 统一处理，背景沿用默认描边，最大化或全屏时隐藏描边。壁纸按比例填满窗口，超出窗口的部分居中裁切。替换包根目录的 `wallpaper.png` 即可更换图片。

浅色和深色调色板来自 `assets/resources/styles/`。会话栏、顶栏、输入框和助手气泡使用半透明底色，其余颜色沿用默认值。同步新版调色板时保留这四处透明度设置。

`metrics.json` 保留壁纸版 760 个逻辑像素的正文与输入框宽度上限，会话栏与内容列的间距配置为 22 个逻辑像素。其余尺寸、按钮、菜单、会话和面板交互均跟随客户端。
