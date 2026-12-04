#include <windows.h>
#include <wincodec.h>
#ifdef __MINGW32__
#define _stdcall __stdcall
#endif
#include "onnxruntime_c_api.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static void check_hr(HRESULT hr, const char* message) {
    if (FAILED(hr)) throw std::runtime_error(message);
}

static std::vector<unsigned char> read_image(const wchar_t* path, UINT& width, UINT& height) {
    IWICImagingFactory* factory = nullptr;
    IWICBitmapDecoder* decoder = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* converter = nullptr;
    IWICStream* stream = nullptr;
    std::vector<unsigned char> encoded;
    check_hr(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_IWICImagingFactory, reinterpret_cast<void**>(&factory)), "Cannot initialize Windows image decoder");
    if (std::wstring(path) == L"stdin") {
        HANDLE handle = GetStdHandle(STD_INPUT_HANDLE);
        if (!handle || handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot access stdin");
        unsigned char buffer[65536];
        DWORD read = 0;
        for (;;) {
            if (!ReadFile(handle, buffer, sizeof(buffer), &read, nullptr)) {
                if (GetLastError() == ERROR_BROKEN_PIPE) break;
                throw std::runtime_error("Cannot read stdin");
            }
            if (!read) break;
            if (encoded.size() + read > 256ULL * 1024 * 1024) throw std::runtime_error("Input stream exceeds 256 MB");
            encoded.insert(encoded.end(), buffer, buffer + read);
        }
        if (encoded.empty()) throw std::runtime_error("Input stream is empty");
        check_hr(factory->CreateStream(&stream), "Cannot create image stream");
        check_hr(stream->InitializeFromMemory(encoded.data(), static_cast<DWORD>(encoded.size())), "Cannot initialize image stream");
        check_hr(factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &decoder), "Cannot decode input stream as an image");
    } else {
        check_hr(factory->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder), "Cannot open input image");
    }
    check_hr(decoder->GetFrame(0, &frame), "Cannot decode image frame");
    check_hr(frame->GetSize(&width, &height), "Cannot read image size");
    if (!width || !height || static_cast<unsigned long long>(width) * height > 100000000ULL)
        throw std::runtime_error("Invalid or oversized image");
    check_hr(factory->CreateFormatConverter(&converter), "Cannot create image converter");
    check_hr(converter->Initialize(frame, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone,
        nullptr, 0.0, WICBitmapPaletteTypeCustom), "Cannot convert image to BGR");
    std::vector<unsigned char> pixels(static_cast<size_t>(width) * height * 3);
    check_hr(converter->CopyPixels(nullptr, width * 3, static_cast<UINT>(pixels.size()), pixels.data()), "Cannot read image pixels");
    converter->Release(); frame->Release(); decoder->Release(); if (stream) stream->Release(); factory->Release();
    return pixels;
}

static void write_stdout(const std::string& text) {
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!handle || handle == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot access stdout");
    DWORD mode;
    if (GetConsoleMode(handle, &mode)) {
        if (text.empty()) return;
        int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
        if (!count) throw std::runtime_error("Output is not valid UTF-8");
        std::wstring wide(static_cast<size_t>(count), L'\0');
        if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), &wide[0], count))
            throw std::runtime_error("Cannot convert output for console");
        size_t offset = 0;
        while (offset < wide.size()) {
            DWORD written = 0, chunk = static_cast<DWORD>(std::min<size_t>(wide.size() - offset, 16384));
            if (!WriteConsoleW(handle, wide.data() + offset, chunk, &written, nullptr) || !written)
                throw std::runtime_error("Cannot write stdout");
            offset += written;
        }
    } else {
        size_t offset = 0;
        while (offset < text.size()) {
            DWORD written = 0, chunk = static_cast<DWORD>(std::min<size_t>(text.size() - offset, 65536));
            if (!WriteFile(handle, text.data() + offset, chunk, &written, nullptr) || !written)
                throw std::runtime_error("Cannot write stdout");
            offset += written;
        }
    }
}

static void check_ort(const OrtApi* api, OrtStatus* status) {
    if (status) {
        std::string message = api->GetErrorMessage(status);
        api->ReleaseStatus(status);
        throw std::runtime_error(message);
    }
}

struct Image { UINT w, h; std::vector<unsigned char> data; };
struct Box { int x0, y0, x1, y1; };

static float sample(const Image& im, double x, double y, int c) {
    x = std::max(0.0, std::min(double(im.w - 1), x));
    y = std::max(0.0, std::min(double(im.h - 1), y));
    int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, int(im.w)-1), y1 = std::min(y0 + 1, int(im.h)-1);
    double dx = x-x0, dy = y-y0;
    auto at = [&](int xx, int yy) { return im.data[(size_t(yy)*im.w+xx)*3+c]; };
    return float((1-dy)*((1-dx)*at(x0,y0)+dx*at(x1,y0)) + dy*((1-dx)*at(x0,y1)+dx*at(x1,y1)));
}

struct Engine {
    const OrtApi* api;
    OrtEnv* env = nullptr;
    OrtSessionOptions* options = nullptr;
    OrtMemoryInfo* memory = nullptr;
    OrtAllocator* allocator = nullptr;
    Engine(const OrtApi* a) : api(a) {
        check_ort(api, api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "ocr", &env));
        check_ort(api, api->CreateSessionOptions(&options));
        check_ort(api, api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memory));
        check_ort(api, api->GetAllocatorWithDefaultOptions(&allocator));
    }
    ~Engine() { api->ReleaseMemoryInfo(memory); api->ReleaseSessionOptions(options); api->ReleaseEnv(env); }
    OrtSession* open(const fs::path& path) {
        OrtSession* session = nullptr;
        check_ort(api, api->CreateSession(env, path.c_str(), options, &session));
        return session;
    }
    std::vector<float> run(OrtSession* session, std::vector<float>& input, const std::vector<int64_t>& dims, std::vector<int64_t>& outdims) {
        OrtValue *iv = nullptr, *ov = nullptr;
        OrtTensorTypeAndShapeInfo* shape = nullptr;
        char *inname = nullptr, *outname = nullptr;
        check_ort(api, api->SessionGetInputName(session, 0, allocator, &inname));
        check_ort(api, api->SessionGetOutputName(session, 0, allocator, &outname));
        check_ort(api, api->CreateTensorWithDataAsOrtValue(memory, input.data(), input.size()*sizeof(float), dims.data(), dims.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &iv));
        check_ort(api, api->Run(session, nullptr, &inname, &iv, 1, &outname, 1, &ov));
        check_ort(api, api->GetTensorTypeAndShape(ov, &shape));
        size_t rank = 0, total = 0;
        check_ort(api, api->GetDimensionsCount(shape, &rank));
        outdims.resize(rank);
        check_ort(api, api->GetDimensions(shape, outdims.data(), rank));
        ONNXTensorElementDataType type;
        check_ort(api, api->GetTensorElementType(shape, &type));
        if (type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT) throw std::runtime_error("Model output is not float32");
        check_ort(api, api->GetTensorShapeElementCount(shape, &total));
        float* data = nullptr;
        check_ort(api, api->GetTensorMutableData(ov, reinterpret_cast<void**>(&data)));
        std::vector<float> result(data, data + total);
        api->ReleaseTensorTypeAndShapeInfo(shape); api->ReleaseValue(ov); api->ReleaseValue(iv);
        allocator->Free(allocator, inname); allocator->Free(allocator, outname);
        return result;
    }
};

static std::vector<Box> detect(Engine& eng, OrtSession* session, const Image& im) {
    double scale = std::min(1.0, 960.0 / std::max(im.w, im.h));
    int w = std::max(32, int(std::round(im.w * scale / 32.0)) * 32);
    int h = std::max(32, int(std::round(im.h * scale / 32.0)) * 32);
    std::vector<float> input(size_t(3)*w*h);
    const float mean[] = {0.485f, 0.456f, 0.406f}, sd[] = {0.229f, 0.224f, 0.225f};
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) for (int c=0; c<3; ++c)
        input[(size_t(c)*h+y)*w+x] = (sample(im, (x+0.5)*im.w/w-0.5, (y+0.5)*im.h/h-0.5, c)/255.0f-mean[c])/sd[c];
    std::vector<int64_t> dims;
    auto map = eng.run(session, input, {1,3,h,w}, dims);
    if (dims.size()!=4 || dims[0]!=1 || dims[1]!=1 || dims[2]!=h || dims[3]!=w)
        throw std::runtime_error("Incompatible text detection model output");
    std::vector<unsigned char> seen(size_t(w)*h, 0);
    std::vector<Box> boxes;
    std::vector<int> queue;
    for (int y=0; y<h; ++y) for (int x=0; x<w; ++x) {
        int start=y*w+x;
        if (seen[start] || map[start] < 0.2f) continue;
        queue.clear(); queue.push_back(start); seen[start]=1;
        int x0=x,x1=x,y0=y,y1=y; double score=0;
        for (size_t q=0; q<queue.size(); ++q) {
            int p=queue[q], px=p%w, py=p/w; score+=map[p];
            x0=std::min(x0,px); x1=std::max(x1,px); y0=std::min(y0,py); y1=std::max(y1,py);
            for (int dy=-1;dy<=1;++dy) for (int dx=-1;dx<=1;++dx) {
                int xx=px+dx, yy=py+dy;
                if (xx<0 || xx>=w || yy<0 || yy>=h) continue;
                int ni=yy*w+xx;
                if (!seen[ni] && map[ni]>=0.2f) {seen[ni]=1;queue.push_back(ni);}
            }
        }
        if (queue.size()<4 || score/queue.size()<0.45 || x1-x0<2 || y1-y0<2) continue;
        boxes.push_back({x0,y0,x1+1,y1+1});
    }
    // Join nearby fragments only when their vertical extents substantially overlap.
    bool changed=true;
    while (changed) {
        changed=false;
        for (size_t i=0;i<boxes.size() && !changed;++i) for (size_t j=i+1;j<boxes.size();++j) {
            Box a=boxes[i], b=boxes[j];
            int ah=a.y1-a.y0, bh=b.y1-b.y0;
            int overlap=std::min(a.y1,b.y1)-std::max(a.y0,b.y0);
            int gap=std::max(0,std::max(a.x0,b.x0)-std::min(a.x1,b.x1));
            if (overlap >= 0.6*std::min(ah,bh) && gap <= 1.2*std::max(ah,bh)) {
                boxes[i]={std::min(a.x0,b.x0),std::min(a.y0,b.y0),std::max(a.x1,b.x1),std::max(a.y1,b.y1)};
                boxes.erase(boxes.begin()+j); changed=true; break;
            }
        }
    }
    for (Box& b : boxes) {
        int pad=std::max(2, int((b.y1-b.y0)*0.45));
        b={std::max(0,int(std::floor(double(b.x0-pad)*im.w/w))),
           std::max(0,int(std::floor(double(b.y0-pad)*im.h/h))),
           std::min(int(im.w),int(std::ceil(double(b.x1+pad)*im.w/w))),
           std::min(int(im.h),int(std::ceil(double(b.y1+pad)*im.h/h)))};
    }
    std::sort(boxes.begin(),boxes.end(),[](const Box& a,const Box& b){return a.y0<b.y0;});
    // Group horizontally aligned regions on the same line, preserving left-to-right order.
    for (size_t i=0;i<boxes.size();) {
        size_t j=i+1; int center=(boxes[i].y0+boxes[i].y1)/2, height=boxes[i].y1-boxes[i].y0;
        while (j<boxes.size() && std::abs((boxes[j].y0+boxes[j].y1)/2-center)<height/2) ++j;
        std::sort(boxes.begin()+i,boxes.begin()+j,[](const Box& a,const Box& b){return a.x0<b.x0;});
        i=j;
    }
    return boxes;
}

static std::string recognize(Engine& eng, OrtSession* session, const Image& im, const Box& box, const std::vector<std::string>& chars) {
    int bw=box.x1-box.x0, bh=box.y1-box.y0;
    int rw=int(std::ceil(48.0*bw/bh)), tw=std::max(320,rw);
    if (rw<=0 || rw>32768) throw std::runtime_error("Text region aspect ratio is too wide");
    std::vector<float> input(size_t(3)*48*tw,0.0f);
    for (int y=0;y<48;++y) for (int x=0;x<rw;++x) for (int c=0;c<3;++c)
        input[(size_t(c)*48+y)*tw+x]=sample(im,box.x0+(x+0.5)*bw/rw-0.5,box.y0+(y+0.5)*bh/48-0.5,c)/127.5f-1.0f;
    std::vector<int64_t> dims;
    auto scores=eng.run(session,input,{1,3,48,tw},dims);
    if (dims.size()!=3 || dims[0]!=1 || dims[1]<=0 || dims[2]!=int64_t(chars.size()))
        throw std::runtime_error("Incompatible recognition model or dictionary");
    std::string result; int64_t previous=-1;
    for (int64_t t=0;t<dims[1];++t) {
        auto row=scores.begin()+t*dims[2];
        int64_t index=std::max_element(row,row+dims[2])-row;
        if (index && index!=previous) result+=chars[size_t(index)];
        previous=index;
    }
    return result;
}

struct TextRegion { Box box; std::string text; };

static bool ends_with(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

static bool ends_sentence(const std::string& text) {
    for (const char* mark : {u8"。", u8"！", u8"？", "!", "?", "."})
        if (ends_with(text, mark)) return true;
    return false;
}

static bool ascii_word(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static std::string format_text(const std::vector<TextRegion>& lines) {
    if (lines.empty()) return {};
    int punctuation = 0;
    std::vector<int> heights, pitches;
    for (size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        heights.push_back(line.box.y1 - line.box.y0);
        for (const char* mark : {u8"，", u8"。", u8"；", u8"：", u8"！", u8"？", ",", ".", ";", "!", "?"})
            if (line.text.find(mark) != std::string::npos) ++punctuation;
        if (i) {
            int delta = (line.box.y0 + line.box.y1 - lines[i-1].box.y0 - lines[i-1].box.y1) / 2;
            if (delta > 0) pitches.push_back(delta);
        }
    }
    std::sort(heights.begin(), heights.end());
    std::sort(pitches.begin(), pitches.end());
    const bool article = punctuation >= 2 && lines.size() >= 2 && !pitches.empty();
    double line_pitch = article ? pitches[(pitches.size() - 1) / 4] : 0;
    double max_pitch = std::min(line_pitch * 1.35, heights[heights.size()/2] * 2.15);
    std::string result = lines[0].text;
    for (size_t i = 1; i < lines.size(); ++i) {
        const auto& a = lines[i-1]; const auto& b = lines[i];
        int ah = a.box.y1-a.box.y0, bh = b.box.y1-b.box.y0;
        double delta = (b.box.y0+b.box.y1-a.box.y0-a.box.y1)/2.0;
        bool wrap = article && delta > std::min(ah,bh)*0.5 && delta <= max_pitch &&
                    std::abs(a.box.x0-b.box.x0) <= 3*std::max(ah,bh) && !ends_sentence(a.text);
        if (wrap) {
            if (!a.text.empty() && !b.text.empty() && ascii_word(static_cast<unsigned char>(a.text.back())) &&
                ascii_word(static_cast<unsigned char>(b.text.front()))) result += ' ';
        } else result += '\n';
        result += b.text;
    }
    return result;
}

static std::string perform_ocr(const Image& image, const std::wstring& model_name, const fs::path& dir) {
    std::wstring name = model_name;
    if (name.size() >= 5 && _wcsicmp(name.c_str() + name.size() - 5, L".onnx") == 0) name.resize(name.size() - 5);
    if (name.empty() || name == L"." || name == L".." || name.find_first_of(L"\\/:") != std::wstring::npos)
        throw std::runtime_error("Model name must be a filename, not a path");
    fs::path model = dir / L"model" / (name + L".onnx");
    std::ifstream in(dir / L"model" / (name + L".txt"), std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open model dictionary");
    std::vector<std::string> chars(1);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (chars.size() == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0) line.erase(0, 3);
        chars.push_back(line);
    }
    chars.push_back(" ");
    HMODULE dll = LoadLibraryW((dir / L"onnxruntime.dll").c_str());
    if (!dll) throw std::runtime_error("Cannot load onnxruntime.dll from executable directory");
    auto get_base = reinterpret_cast<const OrtApiBase* (ORT_API_CALL*)()>(GetProcAddress(dll, "OrtGetApiBase"));
    if (!get_base) throw std::runtime_error("Invalid ONNX Runtime DLL");
    const OrtApi* api = get_base()->GetApi(ORT_API_VERSION);
    if (!api) throw std::runtime_error("Incompatible ONNX Runtime DLL");
    std::string result;
    {
        Engine eng(api);
        OrtSession* det = eng.open(dir / L"model" / L"det.onnx");
        OrtSession* rec = eng.open(model);
        auto boxes = detect(eng, det, image);
        std::vector<TextRegion> lines;
        for (const auto& box : boxes) {
            std::string text = recognize(eng, rec, image, box, chars);
            if (!text.empty()) lines.push_back({box, std::move(text)});
        }
        result = format_text(lines);
        api->ReleaseSession(rec); api->ReleaseSession(det);
    }
    FreeLibrary(dll);
    return result;
}

static void write_output(const std::wstring& path, const std::string& text) {
    if (path.empty()) return;
    if (path == L"stdout") { write_stdout(text); return; }
    std::ofstream out(fs::path(path), std::ios::binary | std::ios::trunc);
    if (!out || !(out.write(text.data(), static_cast<std::streamsize>(text.size())))) throw std::runtime_error("Cannot write output file");
    out.close(); if (!out) throw std::runtime_error("Cannot finish writing output file");
}

#include "ocr_gui.h"

int wmain(int argc, wchar_t** argv) {
    bool gui = false;
    try {
        std::wstring model, input, output;
        for (int i = 1; i < argc; ++i) {
            std::wstring arg = argv[i];
            if (arg == L"--gui") { if (gui) throw std::runtime_error("Duplicate --gui"); gui = true; }
            else if (arg == L"-l") {
                if (!model.empty() || ++i >= argc) throw std::runtime_error("-l requires a model name");
                model = argv[i];
            } else if (arg.size() > 1 && arg[0] == L'-') throw std::runtime_error("Unknown option");
            else if (input.empty()) input = arg;
            else if (output.empty()) output = arg;
            else throw std::runtime_error("Too many arguments");
        }
        if (gui && model.empty()) model = L"rec";
        if (gui && input.empty()) {
            wchar_t path[32768] = {};
            OPENFILENAMEW dialog{}; dialog.lStructSize = sizeof(dialog); dialog.lpstrFile = path;
            dialog.nMaxFile = 32768; dialog.lpstrFilter = L"Images\0*.png;*.jpg;*.jpeg;*.bmp;*.tif;*.tiff;*.gif\0All files\0*.*\0";
            dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
            if (!GetOpenFileNameW(&dialog)) return 0;
            input = path;
        }
        if (input.empty() || model.empty() || (!gui && output.empty())) {
            std::fwprintf(stderr, L"Usage: ocr.exe <input-image> <output-text> -l <model-name> [--gui]\n       ocr.exe [input-image] [output-text] [-l model-name] --gui\n");
            return 2;
        }
        wchar_t module[32768];
        DWORD n = GetModuleFileNameW(nullptr, module, 32768);
        if (!n || n == 32768) throw std::runtime_error("Cannot locate executable");
        fs::path dir = fs::path(module).parent_path();
        HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        check_hr(com, "Cannot initialize COM");
        UINT width, height;
        auto pixels = read_image(input.c_str(), width, height);
        Image image{width, height, std::move(pixels)};
        if (gui) {
            int code = show_ocr_window(std::move(image), model, output, dir);
            CoUninitialize();
            return code;
        }
        auto result = perform_ocr(image, model, dir);
        write_output(output, result);
        CoUninitialize();
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "OCR error: %s\n", e.what());
        if (gui) MessageBoxA(nullptr, e.what(), "OCR error", MB_ICONERROR);
        return 1;
    }
}
