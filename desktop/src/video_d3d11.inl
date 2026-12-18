// Included once inside PaDesk::Screen. GPU surfaces stay on the worker which owns
// the duplication device. The encoder receives private NV12 textures; a WDDM
// driver that cannot import those surfaces falls back to NV12 staging.
namespace {
struct TextureConverter {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VideoDevice> video;
    ComPtr<ID3D11VideoContext> processorContext;
    ComPtr<ID3D11VideoProcessorEnumerator> enumerator;
    ComPtr<ID3D11VideoProcessor> processor;
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_TEXTURE2D_DESC output{};
    QSize source, target;
    bool direct = false;
    bool setup(ID3D11Texture2D *texture, QSize dst, int fps) {
        D3D11_TEXTURE2D_DESC desc{};
        texture->GetDesc(&desc);
        ComPtr<ID3D11Device> current;
        texture->GetDevice(current.GetAddressOf());
        if (!current || desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM ||
            !desc.Width || !desc.Height || dst.isEmpty()) return false;
        const QSize original(int(desc.Width), int(desc.Height));
        if (current.Get() == device.Get() && target == dst && source == original && processor) return true;
        *this = {};
        device = current;
        device->GetImmediateContext(context.GetAddressOf());
        if (!context || FAILED(device.As(&video)) || FAILED(context.As(&processorContext))) return false;
        ComPtr<ID3D10Multithread> lock;
        if (SUCCEEDED(context.As(&lock))) lock->SetMultithreadProtected(TRUE);
        D3D11_VIDEO_PROCESSOR_CONTENT_DESC content{};
        content.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
        content.InputWidth = desc.Width;
        content.InputHeight = desc.Height;
        content.OutputWidth = UINT(dst.width());
        content.OutputHeight = UINT(dst.height());
        content.InputFrameRate = content.OutputFrameRate = {UINT(fps), 1};
        content.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;
        if (FAILED(video->CreateVideoProcessorEnumerator(&content, enumerator.GetAddressOf())) ||
            FAILED(video->CreateVideoProcessor(enumerator.Get(), 0, processor.GetAddressOf()))) return false;
        UINT support = 0;
        if (FAILED(enumerator->CheckVideoProcessorFormat(DXGI_FORMAT_NV12, &support)) ||
            !(support & D3D11_VIDEO_PROCESSOR_FORMAT_SUPPORT_OUTPUT)) return false;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE rgb{};
        rgb.RGB_Range = 0;
        rgb.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_0_255;
        D3D11_VIDEO_PROCESSOR_COLOR_SPACE yuv{};
        yuv.YCbCr_Matrix = 1;
        yuv.Nominal_Range = D3D11_VIDEO_PROCESSOR_NOMINAL_RANGE_16_235;
        processorContext->VideoProcessorSetStreamFrameFormat(processor.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
        processorContext->VideoProcessorSetStreamAutoProcessingMode(processor.Get(), 0, FALSE);
        processorContext->VideoProcessorSetStreamColorSpace(processor.Get(), 0, &rgb);
        processorContext->VideoProcessorSetOutputColorSpace(processor.Get(), &yuv);
        output.Width = UINT(dst.width());
        output.Height = UINT(dst.height());
        output.MipLevels = output.ArraySize = output.SampleDesc.Count = 1;
        output.Format = DXGI_FORMAT_NV12;
        output.BindFlags = D3D11_BIND_RENDER_TARGET;
        output.Usage = D3D11_USAGE_DEFAULT;
        source = original; target = dst;
        return true;
    }
    void attach(IMFTransform *transform) {
        direct = false;
        manager.Reset();
        UINT resetToken = 0;
        ComPtr<IMFAttributes> attributes;
        UINT32 acceptsD3D = 0;
        if (FAILED(transform->GetAttributes(attributes.GetAddressOf())) ||
            FAILED(attributes->GetUINT32(MF_SA_D3D11_AWARE, &acceptsD3D)) || !acceptsD3D ||
            FAILED(MFCreateDXGIDeviceManager(&resetToken, manager.GetAddressOf())) ||
            FAILED(manager->ResetDevice(device.Get(), resetToken))) return;
        direct = SUCCEEDED(transform->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                           reinterpret_cast<ULONG_PTR>(manager.Get())));
    }
    ComPtr<IMFSample> convert(ID3D11Texture2D *bgra) {
        ComPtr<ID3D11Texture2D> nv12;
        if (!video || !processor || FAILED(device->CreateTexture2D(&output, nullptr, nv12.GetAddressOf()))) return {};
        ComPtr<ID3D11VideoProcessorInputView> inputView;
        ComPtr<ID3D11VideoProcessorOutputView> outputView;
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC inputDesc{};
        inputDesc.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC outputDesc{};
        outputDesc.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
        if (FAILED(video->CreateVideoProcessorInputView(bgra, enumerator.Get(), &inputDesc, inputView.GetAddressOf())) ||
            FAILED(video->CreateVideoProcessorOutputView(nv12.Get(), enumerator.Get(), &outputDesc, outputView.GetAddressOf())))
            return {};
        D3D11_VIDEO_PROCESSOR_STREAM stream{};
        stream.Enable = TRUE;
        stream.pInputSurface = inputView.Get();
        if (FAILED(processorContext->VideoProcessorBlt(processor.Get(), outputView.Get(), 0, 1, &stream))) return {};
        const auto size = DWORD(target.width() * target.height() * 3 / 2);
        if (direct) {
            ComPtr<IMFSample> sample;
            ComPtr<IMFMediaBuffer> buffer;
            if (SUCCEEDED(MFCreateSample(sample.GetAddressOf())) &&
                SUCCEEDED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv12.Get(), 0, FALSE, buffer.GetAddressOf())) &&
                SUCCEEDED(buffer->SetCurrentLength(size)) && SUCCEEDED(sample->AddBuffer(buffer.Get()))) return sample;
            return {};
        }
        if (!staging) {
            auto desc = output;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.BindFlags = 0;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(device->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()))) return {};
        }
        context->CopyResource(staging.Get(), nv12.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return {};
        const auto sample = filledSample(size, [&](BYTE *dest) {
            const auto *src = static_cast<const BYTE *>(mapped.pData);
            const auto width = target.width();
            if (int(mapped.RowPitch) == width) std::memcpy(dest, src, size);
            else for (int line = 0; line < target.height() * 3 / 2; ++line)
                std::memcpy(dest + line * width, src + line * mapped.RowPitch, size_t(width));
        });
        context->Unmap(staging.Get(), 0);
        return sample;
    }
};
} // namespace
