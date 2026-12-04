# PP-OCRv6 文字检测与识别

基于 C++ 和 ONNX Runtime 的 Windows 本地 OCR 工具，使用 CPU 推理，无需安装 Python。

## 效果展示

![文字识别效果](screenshot/效果图1.png)

## 环境与文件

支持兼容的 64 位 Windows 系统。请将 `onnxruntime.dll` 和随附的四个 Microsoft C++ 运行库 DLL 放在 `ocr.exe` 同一目录下，并保留 `model` 文件夹。Windows 提供图片解码和 Universal C Runtime。

检测模型为 `model/det.onnx`。识别模型和对应的 UTF-8 字典分别为 `model/<名称>.onnx` 和 `model/<名称>.txt`，名称通过 `-l` 指定；随附模型名称为 `rec`。

## 命令行使用

识别图片并保存到文本文件：

```cmd
ocr.exe "图片路径.png" "输出文本.txt" -l rec
```

测试识别效果并在控制台输出：

```cmd
ocr.exe "图片路径" stdout -l rec
```

弹出窗口查看结果，不在控制台输出识别文本：

```cmd
ocr.exe "图片路径" stdout -l rec --gui
```

也可以直接启动界面并选择图片，或指定输出文件：

```cmd
ocr.exe --gui
ocr.exe "图片路径.png" --gui
ocr.exe "图片路径.png" "输出文本.txt" -l rec --gui
```

图形界面默认使用 `rec` 模型，输出文件路径可省略。指定 `--gui` 时，`stdout` 输出参数会被忽略。识别过程中关闭窗口会取消识别；需要保存输出文件时，请等待识别完成。

结果窗口支持选中文字后右键复制，或使用底部按钮复制全部文字。没有识别结果时会显示提示并禁用复制按钮。图片预览初始适应窗口且不会放大超过 100%；在图片上滚动鼠标滚轮可缩放，拖动可平移。

### 标准输入和输出

使用区分大小写的 `stdin` 作为输入参数，可从标准输入读取编码后的图片数据；使用 `stdout` 作为输出参数，可将文本写入标准输出。例如，在 Windows 命令提示符中：

```cmd
ocr.exe stdin stdout -l rec < image.png > result.txt
```

输入流上限为 256 MB。重定向输出为无 BOM 的 UTF-8，直接输出到控制台时使用 Windows Unicode 控制台 API。错误信息写入标准错误流。

## 搭配 Snipaste 使用

1. 右击 Snipaste 托盘图标，依次打开“首选项” → “输出” → “文字识别”。
2. OCR 引擎选择 `Tesseract`。
3. 可执行文件选择 `ocr.exe`。
4. 参数输入 `-l rec --gui`。

![Snipaste 文字识别设置](screenshot/snipaste软件设置.png)

截图后点击识别，即可在弹出的窗口中查看和复制结果。如果不想弹出窗口，希望直接复制全部识别结果，将参数改为 `-l rec`；截图后点击识别，结果会自动放入剪贴板。

## 识别说明

输出文本采用 UTF-8 编码。对于文章类文本，程序会根据行间距、缩进和标点尝试将换行合并为段落；其他布局保留检测到的行。该处理基于启发式规则，可能出现错误合并或拆分。没有识别结果时会生成空文件，输出文件若已存在则会被覆盖。

检测时图片最长边会缩放至 960 像素，文字区域采用水平矩形，并通过简单规则分组，按从上到下、从左到右排序。旋转文字、极小文字、复杂排版、表格和行距过小的文字可能被漏检、合并或错误排序。使用其他模型时，需要确保模型输入、输出及字符字典兼容。

## 编译

需要支持 C++17 的 64 位 MinGW-w64。在项目根目录打开 PowerShell，运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

脚本会优先使用 `PATH` 中的 `g++.exe`；如果找不到，会提示输入 MinGW 根目录、`bin` 目录或 `g++.exe` 的完整路径。也可以直接指定路径：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -MinGWPath "C:\mingw64"
```

编译成功后，`ocr.exe` 生成在项目根目录。也可以在 MinGW 的 `bin` 目录已加入 `PATH` 时手动编译：

```cmd
g++ -std=c++17 -O2 -municode -static -o ocr.exe src/ocr.cpp -lole32 -lwindowscodecs -luuid -lcomdlg32 -lcomctl32 -lgdi32 -luser32 -lmsimg32
```
