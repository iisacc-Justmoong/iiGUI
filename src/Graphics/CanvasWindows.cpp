#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <iiGUI/NativeCanvas.h>
#include <iiGUI/NativeText.h>
#include <iiGUI/Image.h>
#include <iiGUI/GpuEffects.h>
#include <iiGUI/Direct3DScenePlan.h>
#include <optional>
#include <cstring>

namespace ii::gui::detail {
namespace {
using Microsoft::WRL::ComPtr;
void checked(HRESULT value, const char* operation) {
    if (FAILED(value)) throw std::runtime_error(std::string(operation)+" (HRESULT "+std::to_string(value)+")");
}
const char shader[] = R"hlsl(
struct Panel { float4 bounds, top, bottom; float radius,stroke; float2 padding; };
StructuredBuffer<Panel> panels : register(t0);
cbuffer View : register(b0) { float2 size; float2 padding; float4 effect_bounds, effect_tint, effect_border, effect_style, effect_underlay, effect_base, effect_highlight; };
struct Varying { float4 position : SV_POSITION; float2 local : TEXCOORD0;
    float2 size : TEXCOORD1; float4 top : COLOR0; float4 bottom : COLOR1; float radius : TEXCOORD2; float stroke : TEXCOORD3; };
Varying vertex_main(uint vertex : SV_VertexID, uint instance : SV_InstanceID) {
    const float2 corners[] = {float2(0,0),float2(1,0),float2(0,1),float2(0,1),float2(1,0),float2(1,1)};
    Panel p=panels[instance]; float2 uv=corners[vertex]; float2 xy=p.bounds.xy+uv*p.bounds.zw;
    Varying v; v.position=float4(xy.x/size.x*2-1,1-xy.y/size.y*2,0,1);
    v.local=uv*p.bounds.zw; v.size=p.bounds.zw; v.top=p.top; v.bottom=p.bottom; v.radius=p.radius;v.stroke=p.stroke; return v;
}
float4 fragment_main(Varying v) : SV_TARGET {
    float2 q=abs(v.local-v.size*0.5)-(v.size*0.5-v.radius);
    float distance=length(max(q,0))+min(max(q.x,q.y),0)-v.radius;
    float coverage=saturate(0.5-distance/max(abs(ddx(distance))+abs(ddy(distance)),0.0001));
    if(v.stroke>0){float radius=max(0,v.radius-v.stroke);float2 q=abs(v.local-v.size*.5)-(v.size*.5-v.stroke-radius);float d=length(max(q,0))+min(max(q.x,q.y),0)-radius;coverage=max(0,coverage-saturate(.5-d/max(abs(ddx(d))+abs(ddy(d)),.0001)));}
    float4 color=lerp(v.top,v.bottom,saturate(v.local.y/v.size.y));
    color.a*=coverage; return float4(color.rgb*color.a,color.a);
}
Texture2D<float4> glyphs : register(t1);
float4 text_vertex(uint vertex : SV_VertexID) : SV_POSITION {
    const float2 corners[]={float2(-1,1),float2(1,1),float2(-1,-1),float2(-1,-1),float2(1,1),float2(1,-1)};
    return float4(corners[vertex],0,1);
}
float4 text_fragment(float4 position : SV_POSITION) : SV_TARGET {
    uint width,height;glyphs.GetDimensions(width,height);int2 pixel=int2(position.xy-effect_bounds.xy);if(any(pixel<0)||any(pixel>=int2(width,height)))return 0;
    float4 color=glyphs.Load(int3(pixel,0));
    return float4(color.rgb*color.a,color.a);
}
// The retained scene is premultiplied in linear light and stored through an
// sRGB view. DWM expects the UNORM swapchain bytes premultiplied in sRGB.
float4 composition_fragment(float4 position : SV_POSITION) : SV_TARGET {
    float4 value=glyphs.Load(int3(int2(position.xy),0));
    float alpha=saturate(value.a);if(alpha<=0)return 0;
    float3 straight=saturate(value.rgb/alpha);
    float3 low=straight*12.92;
    float3 high=1.055*pow(straight,1.0/2.4)-0.055;
    float3 encoded=lerp(low,high,step(float3(0.0031308,0.0031308,0.0031308),straight));
    return float4(encoded*alpha,alpha);
}

Texture2D<float4> shape_image : register(t2);
Texture2D<float4> underlay_image : register(t3);
Texture2D<float4> background_scene : register(t4);
Texture2D<float4> content_scene : register(t5);
SamplerState linear_clamp : register(s0);
float shape_distance(float2 sample_point,float4 bounds,float radius) {
    float2 q=abs(sample_point-bounds.xy-bounds.zw*.5)-(bounds.zw*.5-radius);
    return length(max(q,0))+min(max(q.x,q.y),0)-radius;
}
bool effect_flag(uint n){return (uint(effect_style.w)&n)!=0;}
float shape_mask(float2 sample_point){if(effect_flag(2)){float2 uv=(sample_point-effect_bounds.xy)/effect_bounds.zw;if(any(uv<0)||any(uv>1))return 0;return shape_image.SampleLevel(linear_clamp,uv,0).a;}return saturate(.5-shape_distance(sample_point,effect_bounds,effect_style.x)*padding.x);}
float4 effect_over(float4 a,float4 b){return a+b*(1-a.a);}
float4 input_at(float2 sample_point){
    float4 value=float4(effect_base.rgb*effect_base.a,effect_base.a);
    // Render targets are already premultiplied in linear color. Only uploaded
    // straight-alpha images need multiplication before source-over blending.
    if(effect_flag(8))value=effect_over(glyphs.SampleLevel(linear_clamp,sample_point/size,0),value);
    if(effect_flag(32))value=effect_over(background_scene.SampleLevel(linear_clamp,sample_point/size,0),value);
    if(effect_flag(64))value=effect_over(content_scene.SampleLevel(linear_clamp,sample_point/size,0),value);
    if(effect_flag(4)){float2 uv=(sample_point-effect_underlay.xy)/effect_underlay.zw;if(all(uv>=0)&&all(uv<=1)){float4 image=underlay_image.SampleLevel(linear_clamp,uv,0);if(effect_flag(16)){uint a=asuint(effect_highlight.z),b=asuint(effect_highlight.w);float4 tint=float4(f16tof32(a&65535),f16tof32(a>>16),f16tof32(b&65535),f16tof32(b>>16));image=float4(tint.rgb,image.a*tint.a);}image.rgb*=image.a;value=effect_over(image,value);}}return value;}
float4 effect_fragment(float4 position : SV_POSITION) : SV_TARGET {
    float scale=padding.x,opacity=padding.y,blur=effect_style.y;float2 sample_point=position.xy/scale;bool shadow=effect_flag(1);
    if(opacity<=0||shape_distance(sample_point,effect_bounds,effect_flag(2)?0:effect_style.x)>(shadow?blur+1:1))return 0;
    float coverage=shape_mask(sample_point);float4 paint;
    if(shadow){if(blur>.01){coverage=0;float total=0,sigma=blur/3,step_size=blur/6;[loop]for(int y=-6;y<=6;++y)[loop]for(int x=-6;x<=6;++x){float2 offset=float2(x,y)*step_size;float weight=exp(-dot(offset,offset)/(2*sigma*sigma));coverage+=shape_mask(sample_point+offset)*weight;total+=weight;}coverage/=total;}float alpha=coverage*effect_tint.a*opacity;return float4(effect_tint.rgb*alpha,alpha);}
    if(blur>.01){paint=0;float total=0,sigma=blur/3,step_size=blur/6;[loop]for(int y=-6;y<=6;++y)[loop]for(int x=-6;x<=6;++x){float2 offset=float2(x,y)*step_size;float weight=exp(-dot(offset,offset)/(2*sigma*sigma));paint+=input_at(sample_point+offset)*weight;total+=weight;}paint/=total;}else paint=input_at(sample_point);
    paint=effect_over(float4(effect_tint.rgb*effect_tint.a,effect_tint.a),paint);
    float border_width=effect_style.z;if(border_width>0&&effect_border.a>0){float4 inner=effect_bounds+float4(border_width,border_width,-2*border_width,-2*border_width);float inside=saturate(.5-shape_distance(sample_point,inner,max(0,effect_style.x-border_width))*scale);float alpha=saturate((coverage-inside)/max(coverage,.0001))*effect_border.a;paint=effect_over(float4(effect_border.rgb*alpha,alpha),paint);}
    float light=effect_highlight.x*saturate((coverage-shape_mask(sample_point-float2(0,effect_highlight.y)))/max(coverage,.0001));paint=effect_over(float4(light,light,light,light),paint);return paint*(coverage*opacity);
}

)hlsl";
ComPtr<ID3DBlob> compile(const char* entry, const char* profile) {
    ComPtr<ID3DBlob> code, errors;
    auto result=D3DCompile(shader,sizeof(shader)-1,"iiGUI panels",nullptr,nullptr,entry,profile,
        D3DCOMPILE_ENABLE_STRICTNESS|D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
    if (FAILED(result) && errors) throw std::runtime_error(std::string("D3D11 shader: ")+
        std::string(static_cast<const char*>(errors->GetBufferPointer()),errors->GetBufferSize()));
    checked(result,"Cannot compile native D3D11 shader"); return code;
}
std::string utf8(const wchar_t* text) {
    const int size=WideCharToMultiByte(CP_UTF8,0,text,-1,nullptr,0,nullptr,nullptr);
    if (size<=1) return "Direct3D 11 adapter";
    std::string value(static_cast<std::size_t>(size),'\0');
    WideCharToMultiByte(CP_UTF8,0,text,-1,value.data(),size,nullptr,nullptr);
    value.pop_back(); return value;
}
}
struct PlatformCanvas::Impl final {
    HWND window=nullptr;
    HINSTANCE instance=GetModuleHandleW(nullptr);
    std::wstring class_name;
    bool registered=false;
    bool external_swapchain=false,composition_output=false;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> swapchain;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> fragment;
    ComPtr<ID3D11VertexShader> text_vertex;
    ComPtr<ID3D11PixelShader> text_fragment, effect_fragment, composition_fragment;
    ComPtr<ID3D11SamplerState> effect_sampler;
    ComPtr<ID3D11Texture2D> content_snapshot, current_snapshot;
    ComPtr<ID3D11ShaderResourceView> content_view, current_view;
    ComPtr<ID3D11Buffer> view;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11RasterizerState> rasterizer;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> composition_source;
    struct Layer final { ComPtr<ID3D11ShaderResourceView> foreground; ForegroundKey key;PixelClip region{};ComPtr<ID3D11Buffer> panels;ComPtr<ID3D11ShaderResourceView> panel_view;PanelKey geometry; };
    std::vector<Layer> layers;
    struct SceneTarget final {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> render;
        ComPtr<ID3D11ShaderResourceView> sampled;
        std::vector<Layer> layers;
    };
    std::vector<SceneTarget> scene_targets;
    struct EffectAsset{std::shared_ptr<const RasterImage> image;ComPtr<ID3D11ShaderResourceView> view;};
    std::vector<EffectAsset> effect_assets;
    ID3D11ShaderResourceView* effect_image(std::shared_ptr<const RasterImage> image){
        if(!image)return nullptr;
        for(const auto& entry:effect_assets)if(entry.image==image)return entry.view.Get();
        D3D11_TEXTURE2D_DESC desc{};desc.Width=image->width();desc.Height=image->height();desc.MipLevels=desc.ArraySize=1;desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;desc.SampleDesc.Count=1;desc.Usage=D3D11_USAGE_IMMUTABLE;desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{image->rgba().data(),UINT(image->width()*4),0};ComPtr<ID3D11Texture2D> texture;checked(device->CreateTexture2D(&desc,&data,&texture),"Cannot upload effect image");EffectAsset asset{image,{}};checked(device->CreateShaderResourceView(texture.Get(),nullptr,&asset.view),"Cannot create effect image sampler");effect_assets.push_back(std::move(asset));++statistics.effect_image_uploads;return effect_assets.back().view.Get();
    }

    std::optional<CanvasFrame> previous;
    double previous_scale=0;
    GraphicsInfo statistics;

    ~Impl() {
        if (context) { context->ClearState(); context->Flush(); }
        swapchain.Reset();
        if (window) DestroyWindow(window);
        if (registered) UnregisterClassW(class_name.c_str(),instance);
    }
    static LRESULT CALLBACK procedure(HWND window,UINT message,WPARAM w,LPARAM l) noexcept {
        if(message==WM_NCHITTEST)return HTTRANSPARENT;
        if (message==WM_ERASEBKGND) return 1;
        if (message==WM_PAINT) { PAINTSTRUCT p{}; BeginPaint(window,&p); EndPaint(window,&p); return 0; }
        return DefWindowProcW(window,message,w,l);
    }
    void initialize(HWND parent,Acceleration,IDXGISwapChain* external=nullptr,bool premultiplied_srgb=false) {
        composition_output=premultiplied_srgb;
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL level{};
        HRESULT result=S_OK;
        if(external){
            swapchain=external;external_swapchain=true;
            result=external->GetDevice(IID_PPV_ARGS(&device));
            checked(result,"External swapchain does not expose a D3D11 device");
            device->GetImmediateContext(&context);
            if(!context || device->GetFeatureLevel()<D3D_FEATURE_LEVEL_11_0)
                throw std::runtime_error("External swapchain requires a D3D11 feature-level 11 device");
        }else result=D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_HARDWARE,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels,1,D3D11_SDK_VERSION,&device,&level,&context);
        statistics.hardware=SUCCEEDED(result);
        checked(result,"No suitable Direct3D 11 hardware device");
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory> factory;
        checked(device.As(&dxgi),"Cannot access DXGI device");
        checked(dxgi->GetAdapter(&adapter),"Cannot access DXGI adapter");
        DXGI_ADAPTER_DESC description{};
        checked(adapter->GetDesc(&description),"Cannot identify DXGI adapter");
        ComPtr<IDXGIAdapter1> adapter1;
        if (SUCCEEDED(adapter.As(&adapter1))) {
            DXGI_ADAPTER_DESC1 details{};
            checked(adapter1->GetDesc1(&details),"Cannot query DXGI adapter flags");
            if (details.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) statistics.hardware=false;
        }
        if (!statistics.hardware)
            throw std::runtime_error("DXGI adapter reports software rendering; native hardware acceleration is unavailable");
        checked(adapter->GetParent(IID_PPV_ARGS(&factory)),"Cannot access DXGI factory");
        statistics.api=GraphicsApi::direct3d11;
        statistics.adapter=utf8(description.Description);
        statistics.srgb_attachment=true;
        statistics.backdrop_supported=statistics.shadow_supported=statistics.content_transform_supported=statistics.scene_sources_supported=true;
        if(!external){
        class_name=L"iiGUI.Canvas."+std::to_wstring(reinterpret_cast<std::uintptr_t>(this));
        WNDCLASSEXW type{}; type.cbSize=sizeof(type); type.lpfnWndProc=procedure;
        type.hInstance=instance; type.lpszClassName=class_name.c_str();
        if (!RegisterClassExW(&type)) throw std::runtime_error("Cannot register D3D11 child window");
        registered=true;
        window=CreateWindowExW(0,class_name.c_str(),L"",WS_CHILD|WS_CLIPSIBLINGS,0,0,1,1,parent,nullptr,instance,nullptr);
        if (!window) throw std::runtime_error("Cannot create D3D11 child surface");
        DXGI_SWAP_CHAIN_DESC swap{};
        swap.BufferDesc.Width=swap.BufferDesc.Height=1;
        swap.BufferDesc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        swap.SampleDesc.Count=1; swap.BufferUsage=DXGI_USAGE_RENDER_TARGET_OUTPUT;
        swap.BufferCount=2; swap.OutputWindow=window; swap.Windowed=TRUE;
        swap.SwapEffect=DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        checked(factory->CreateSwapChain(device.Get(),&swap,&swapchain),"Cannot create D3D11 flip swapchain");
        checked(factory->MakeWindowAssociation(window,DXGI_MWA_NO_ALT_ENTER),"Cannot set DXGI window association");
        }
        auto vs=compile("vertex_main","vs_5_0"), ps=compile("fragment_main","ps_5_0");
        checked(device->CreateVertexShader(vs->GetBufferPointer(),vs->GetBufferSize(),nullptr,&vertex),"Cannot create D3D11 vertex pipeline");
        checked(device->CreatePixelShader(ps->GetBufferPointer(),ps->GetBufferSize(),nullptr,&fragment),"Cannot create D3D11 pixel pipeline");
        auto tvs=compile("text_vertex","vs_5_0"), tps=compile("text_fragment","ps_5_0");
        checked(device->CreateVertexShader(tvs->GetBufferPointer(),tvs->GetBufferSize(),nullptr,&text_vertex),"Cannot create D3D11 text vertex pipeline");
        checked(device->CreatePixelShader(tps->GetBufferPointer(),tps->GetBufferSize(),nullptr,&text_fragment),"Cannot create D3D11 text pixel pipeline");
        if(composition_output){
            auto shader_code=compile("composition_fragment","ps_5_0");
            checked(device->CreatePixelShader(shader_code->GetBufferPointer(),shader_code->GetBufferSize(),nullptr,&composition_fragment),"Cannot create transparent composition pixel pipeline");
        }
        auto effect=compile("effect_fragment","ps_5_0");
        checked(device->CreatePixelShader(effect->GetBufferPointer(),effect->GetBufferSize(),nullptr,&effect_fragment),"Cannot create D3D11 material pipeline");
        D3D11_SAMPLER_DESC sampler{};sampler.Filter=D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU=sampler.AddressV=sampler.AddressW=D3D11_TEXTURE_ADDRESS_CLAMP;sampler.MaxLOD=D3D11_FLOAT32_MAX;
        checked(device->CreateSamplerState(&sampler,&effect_sampler),"Cannot create D3D11 material sampler");
        D3D11_BUFFER_DESC uniform{}; uniform.ByteWidth=sizeof(GpuEffect); uniform.Usage=D3D11_USAGE_DEFAULT;
        uniform.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        checked(device->CreateBuffer(&uniform,nullptr,&view),"Cannot create D3D11 viewport constant buffer");
        D3D11_BLEND_DESC blending{};
        auto& b=blending.RenderTarget[0]; b.BlendEnable=TRUE;
        b.SrcBlend=b.SrcBlendAlpha=D3D11_BLEND_ONE;
        b.DestBlend=b.DestBlendAlpha=D3D11_BLEND_INV_SRC_ALPHA;
        b.BlendOp=b.BlendOpAlpha=D3D11_BLEND_OP_ADD; b.RenderTargetWriteMask=D3D11_COLOR_WRITE_ENABLE_ALL;
        checked(device->CreateBlendState(&blending,&blend),"Cannot create D3D11 linear blend state");
        D3D11_RASTERIZER_DESC raster{}; raster.FillMode=D3D11_FILL_SOLID; raster.CullMode=D3D11_CULL_NONE;
        raster.DepthClipEnable=TRUE;raster.ScissorEnable=TRUE;
        checked(device->CreateRasterizerState(&raster,&rasterizer),"Cannot create D3D11 rasterizer state");
    }
    void allocate_scene(SceneTarget& state,std::uint32_t width,std::uint32_t height) {
        if(state.texture)return;
        D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;
        desc.MipLevels=desc.ArraySize=1;desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;desc.Usage=D3D11_USAGE_DEFAULT;
        desc.BindFlags=D3D11_BIND_RENDER_TARGET|D3D11_BIND_SHADER_RESOURCE;
        D3D11_RENDER_TARGET_VIEW_DESC rtv{};rtv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        rtv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> render;
        ComPtr<ID3D11ShaderResourceView> sampled;
        checked(device->CreateTexture2D(&desc,nullptr,&texture),"Cannot allocate D3D11 source scene");
        checked(device->CreateRenderTargetView(texture.Get(),&rtv,&render),"Cannot create D3D11 scene target");
        checked(device->CreateShaderResourceView(texture.Get(),&srv,&sampled),"Cannot create D3D11 scene sampler");
        state.texture=std::move(texture);state.render=std::move(render);state.sampled=std::move(sampled);
    }
    void draw_pass(const CanvasFrame& frame,ID3D11Texture2D* attachment,ID3D11RenderTargetView* render,
            std::vector<Layer>& layers,std::optional<Rect> crop,double scale,std::uint32_t width,std::uint32_t height) {
        context->OMSetRenderTargets(1,&render,nullptr);
        const float alpha=frame.background.alpha;
        const float clear[]{frame.background.red*alpha,frame.background.green*alpha,frame.background.blue*alpha,alpha};
        context->ClearRenderTargetView(render,clear);
        D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};
        context->RSSetViewports(1,&viewport);context->RSSetState(rasterizer.Get());
        context->OMSetBlendState(blend.Get(),nullptr,0xffffffff);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        const GpuEffect size{{frame.viewport.width,frame.viewport.height,float(scale),1},{},{},{},{},{},{},{}};
        context->UpdateSubresource(view.Get(),0,nullptr,&size,0,0);
        auto* uniform=view.Get();context->VSSetConstantBuffers(0,1,&uniform);context->PSSetConstantBuffers(0,1,&uniform);
        const auto batches=canvas_batch_layers(frame);const auto& views=batches.views;layers.resize(views.size());
        for(std::size_t i=0;i<views.size();++i) {
            const auto layer=views[i];auto& cached=layers[i];
            const auto snapshot=[&](ID3D11Texture2D* destination){context->OMSetRenderTargets(0,nullptr,nullptr);context->CopyResource(destination,attachment);context->OMSetRenderTargets(1,&render,nullptr);++statistics.backdrop_copies;};
            if(i==1&&content_snapshot)snapshot(content_snapshot.Get());
            if(layer.backdrop&&layer.backdrop->source==BackdropSource::previous_layers)snapshot(current_snapshot.Get());
            const auto clip=scene_clip_pixels(layer,crop,scale,width,height);
            if(!clip.width || !clip.height) { cached.foreground.Reset();cached.key={};if(!cached.geometry.matches(batches.panel_layers(i))){cached.panels.Reset();cached.panel_view.Reset();cached.geometry.clear();}continue; }
            const D3D11_RECT scissor{LONG(clip.x),LONG(clip.y),LONG(clip.x+clip.width),LONG(clip.y+clip.height)};
            context->RSSetScissorRects(1,&scissor);
            const auto effect_draw=[&](bool shadow){const auto params=effect_parameters(layer,frame.viewport,scale,shadow);context->UpdateSubresource(view.Get(),0,nullptr,&params,0,0);
                auto* source=(!shadow&&layer.backdrop->source==BackdropSource::previous_layers)?current_view.Get():content_view.Get();
                const auto* material=shadow?nullptr:&*layer.backdrop;
                const auto scene=[&](const std::optional<std::size_t>& index)->ID3D11ShaderResourceView* {
                    return index?scene_targets[*index].sampled.Get():nullptr;
                };
                ID3D11ShaderResourceView* sources[]{source,
                    effect_image(shadow?layer.shadow->mask:material->mask),
                    effect_image(shadow?std::shared_ptr<const RasterImage>{}:material->underlay),
                    material?scene(material->background_scene):nullptr,
                    material?scene(material->content_scene):nullptr};
                context->PSSetShaderResources(1,5,sources);auto* sampler=effect_sampler.Get();context->PSSetSamplers(0,1,&sampler);
                context->VSSetShader(text_vertex.Get(),nullptr,0);context->PSSetShader(effect_fragment.Get(),nullptr,0);context->Draw(6,0);
                if(shadow){++statistics.shadow_masks;if(layer.shadow->blur_radius>.01)++statistics.shadow_blurs;}
                else if(layer.backdrop->blur_radius>.01)++statistics.backdrop_blurs;
                ID3D11ShaderResourceView* empty[5]{};context->PSSetShaderResources(1,5,empty);};
            if(layer.shadow)effect_draw(true);if(layer.backdrop)effect_draw(false);
            context->UpdateSubresource(view.Get(),0,nullptr,&size,0,0);
            context->VSSetShader(vertex.Get(),nullptr,0); context->PSSetShader(fragment.Get(),nullptr,0);
            const auto count=batches.panel_count(i);const auto geometry=batches.panel_layers(i);
            if (count) {
                if(!cached.panels||!cached.panel_view||!cached.geometry.matches(geometry)){
                    const auto packed=pack_panel_batch(geometry,count);PanelKey next;next.assign(geometry);
                    D3D11_BUFFER_DESC desc{}; desc.ByteWidth=static_cast<UINT>(packed.size()*sizeof(GpuPanel));
                    desc.Usage=D3D11_USAGE_IMMUTABLE; desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                    desc.MiscFlags=D3D11_RESOURCE_MISC_BUFFER_STRUCTURED; desc.StructureByteStride=sizeof(GpuPanel);
                    D3D11_SUBRESOURCE_DATA data{packed.data(),0,0};
                    ComPtr<ID3D11Buffer> instances;
                    checked(device->CreateBuffer(&desc,&data,&instances),"Cannot allocate D3D11 panel instances");
                    D3D11_SHADER_RESOURCE_VIEW_DESC srv{}; srv.ViewDimension=D3D11_SRV_DIMENSION_BUFFER;
                    srv.Buffer.NumElements=static_cast<UINT>(packed.size());
                    ComPtr<ID3D11ShaderResourceView> resource;
                    checked(device->CreateShaderResourceView(instances.Get(),&srv,&resource),"Cannot create D3D11 instance view");
                    cached.panels=std::move(instances);cached.panel_view=std::move(resource);cached.geometry=std::move(next);++statistics.geometry_uploads;
                }
                auto* input=cached.panel_view.Get(); context->VSSetShaderResources(0,1,&input);
                context->DrawInstanced(6,static_cast<UINT>(count),0,0);++statistics.geometry_draw_batches;
                ID3D11ShaderResourceView* empty=nullptr; context->VSSetShaderResources(0,1,&empty);
            }else{cached.panels.Reset();cached.panel_view.Reset();cached.geometry.clear();}
            if (layer.foreground()) {
                if(!cached.foreground || !cached.key.matches(frame.viewport,scale,layer,true)) {
                auto raster=rasterize_foreground_region(frame.viewport,layer,scale,true);const auto& bitmap=raster.pixels;cached.region=raster.region;
                D3D11_TEXTURE2D_DESC desc{}; desc.Width=bitmap.width; desc.Height=bitmap.height;
                desc.MipLevels=desc.ArraySize=1; desc.SampleDesc.Count=1;
                desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; desc.Usage=D3D11_USAGE_IMMUTABLE;
                desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                D3D11_SUBRESOURCE_DATA data{bitmap.rgba.data(),bitmap.width*4,0};
                ComPtr<ID3D11Texture2D> glyphs;
                checked(device->CreateTexture2D(&desc,&data,&glyphs),"Cannot allocate D3D11 text texture");
                ComPtr<ID3D11ShaderResourceView> resource;
                checked(device->CreateShaderResourceView(glyphs.Get(),nullptr,&resource),"Cannot create D3D11 foreground view");
                cached.foreground=std::move(resource);cached.key.assign(frame.viewport,scale,layer,true);
                ++statistics.foreground_rasterizations;
                }
                statistics.foreground_texture_bytes+=std::uint64_t(cached.region.width)*cached.region.height*4;
                auto foreground=size;foreground.bounds[0]=float(cached.region.x);foreground.bounds[1]=float(cached.region.y);context->UpdateSubresource(view.Get(),0,nullptr,&foreground,0,0);
                auto* input=cached.foreground.Get(); context->PSSetShaderResources(1,1,&input);
                context->VSSetShader(text_vertex.Get(),nullptr,0); context->PSSetShader(text_fragment.Get(),nullptr,0);
                context->Draw(6,0);
                ID3D11ShaderResourceView* empty=nullptr; context->PSSetShaderResources(1,1,&empty);
            } else { cached.foreground.Reset();cached.key={}; }
        }
        context->OMSetRenderTargets(0,nullptr,nullptr);
        ++statistics.scene_renders;
    }
    void draw(const CanvasFrame& frame,double scale,std::stop_token stop={}) {
        const auto check_cancelled=[&]{if(stop.stop_requested())throw std::runtime_error("Direct3D frame was cancelled");};
        check_cancelled();
        const auto [width,height]=canvas_pixels(frame,scale);
        const bool resized=!texture||statistics.pixel_width!=width||statistics.pixel_height!=height;
        const bool changed=resized||!previous||*previous!=frame||previous_scale!=scale;
        std::optional<Direct3DScenePlan> plan;
        if(changed){
            plan=direct3d_scene_plan(frame,width,height,composition_output);
            if(!plan)throw std::invalid_argument("Invalid Direct3D source scene graph");
            statistics.effect_texture_budget_bytes=effect_texture_budget(width,height);
            if(!direct3d_scene_budget_ok(*plan,width,height))
                throw std::runtime_error("Direct3D source scene and effect textures exceed the effect budget");
        }
        bool committed=false;
        struct Guard final {std::optional<CanvasFrame>& previous;bool& committed;~Guard(){if(!committed)previous.reset();}} guard{previous,committed};
        if(!external_swapchain && !SetWindowPos(window,nullptr,static_cast<int>(std::lround(frame.viewport.x*scale)),
            static_cast<int>(std::lround(frame.viewport.y*scale)),width,height,SWP_NOZORDER|SWP_NOACTIVATE|SWP_SHOWWINDOW))
            throw std::runtime_error("Cannot position D3D11 canvas child surface");
        if(external_swapchain){
            ComPtr<ID3D11Texture2D> external_buffer;
            checked(swapchain->GetBuffer(0,IID_PPV_ARGS(&external_buffer)),"Cannot access external D3D11 swapchain buffer");
            D3D11_TEXTURE2D_DESC description{};external_buffer->GetDesc(&description);
            if(description.Width!=width || description.Height!=height || description.SampleDesc.Count!=1 ||
               (description.Format!=DXGI_FORMAT_R8G8B8A8_UNORM && description.Format!=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB))
                throw std::runtime_error("External D3D11 swapchain must match the requested size and RGBA8 format");
        }
        if(resized){
            ID3D11ShaderResourceView* empty[5]{};context->PSSetShaderResources(1,5,empty);
            context->OMSetRenderTargets(0,nullptr,nullptr);
            target.Reset();composition_source.Reset();texture.Reset();
            for(auto& scene:scene_targets){scene.render.Reset();scene.sampled.Reset();scene.texture.Reset();}
            content_snapshot.Reset();current_snapshot.Reset();content_view.Reset();current_view.Reset();
            if(!external_swapchain)
                checked(swapchain->ResizeBuffers(0,width,height,DXGI_FORMAT_UNKNOWN,0),"Cannot resize D3D11 swapchain");
            D3D11_TEXTURE2D_DESC desc{};desc.Width=width;desc.Height=height;
            desc.MipLevels=desc.ArraySize=1;desc.SampleDesc.Count=1;
            desc.Format=DXGI_FORMAT_R8G8B8A8_TYPELESS;desc.Usage=D3D11_USAGE_DEFAULT;
            desc.BindFlags=D3D11_BIND_RENDER_TARGET|(composition_output?D3D11_BIND_SHADER_RESOURCE:0);
            checked(device->CreateTexture2D(&desc,nullptr,&texture),"Cannot allocate D3D11 canvas attachment");
            D3D11_RENDER_TARGET_VIEW_DESC rtv{};rtv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            rtv.ViewDimension=D3D11_RTV_DIMENSION_TEXTURE2D;
            checked(device->CreateRenderTargetView(texture.Get(),&rtv,&target),"Cannot create D3D11 sRGB view");
            if(composition_output){
                D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
                checked(device->CreateShaderResourceView(texture.Get(),&srv,&composition_source),"Cannot sample the transparent composition scene");
            }
            statistics.pixel_width=width;statistics.pixel_height=height;
        }
        if(changed){
            if(plan->effects&&!content_snapshot){
                D3D11_TEXTURE2D_DESC desc{};texture->GetDesc(&desc);desc.BindFlags=D3D11_BIND_SHADER_RESOURCE;
                ComPtr<ID3D11Texture2D> content,current;
                ComPtr<ID3D11ShaderResourceView> content_sampler,current_sampler;
                checked(device->CreateTexture2D(&desc,nullptr,&content),"Cannot allocate D3D11 content snapshot");
                checked(device->CreateTexture2D(&desc,nullptr,&current),"Cannot allocate D3D11 layer snapshot");
                D3D11_SHADER_RESOURCE_VIEW_DESC srv{};srv.Format=DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
                srv.ViewDimension=D3D11_SRV_DIMENSION_TEXTURE2D;srv.Texture2D.MipLevels=1;
                checked(device->CreateShaderResourceView(content.Get(),&srv,&content_sampler),"Cannot create D3D11 content sampler");
                checked(device->CreateShaderResourceView(current.Get(),&srv,&current_sampler),"Cannot create D3D11 layer sampler");
                content_snapshot=std::move(content);current_snapshot=std::move(current);
                content_view=std::move(content_sampler);current_view=std::move(current_sampler);
            }
            statistics.cached_texture_bytes=std::uint64_t(width)*height*(content_snapshot?12:4);
            statistics.backdrop_texture_bytes=plan->captures?plan->snapshot_bytes:0;
            statistics.scene_texture_bytes=plan->scene_bytes;
            statistics.effect_image_texture_bytes=plan->asset_bytes;
            statistics.foreground_texture_bytes=0;
            std::erase_if(effect_assets,[&](const auto& asset){return std::ranges::find(plan->assets,asset.image)==plan->assets.end();});
            for(const auto& image:plan->assets)effect_image(image);
            scene_targets.resize(frame.scenes.size());
            std::array<bool,maximum_canvas_scenes> active{};
            for(std::size_t i=0;i<plan->order.count;++i)active[plan->order.order[i]]=true;
            for(std::size_t i=0;i<scene_targets.size();++i)if(!active[i])scene_targets[i]={};
            std::array<bool,maximum_canvas_scenes> available{};
            for(std::size_t i=0;i<plan->order.count;++i){const auto index=plan->order.order[i];available[index]=scene_targets[index].texture.Get()!=nullptr;}
            const auto dirty=scene_rebuilds(frame,plan->order,previous?&*previous:nullptr,available,resized||previous_scale!=scale);
            // Dependencies are rendered first. Each source owns its target and
            // foreground cache, while snapshots are reused in command order.
            for(std::size_t i=0;i<plan->order.count;++i){
                const auto index=plan->order.order[i];auto& state=scene_targets[index];
                if(dirty[index]){
                    allocate_scene(state,width,height);
                    const auto source=canvas_scene_frame(frame.scenes[index]);
                    draw_pass(source,state.texture.Get(),state.render.Get(),state.layers,frame.scenes[index].bounds,scale,width,height);
                }else for(const auto& layer:state.layers)if(layer.foreground)
                    statistics.foreground_texture_bytes+=std::uint64_t(layer.region.width)*layer.region.height*4;
            }
            draw_pass(frame,texture.Get(),target.Get(),layers,{},scale,width,height);
        }
        ComPtr<ID3D11Texture2D> back;
        CanvasFrame retained_frame=frame;
        check_cancelled();
        checked(swapchain->GetBuffer(0,IID_PPV_ARGS(&back)),"Cannot access D3D11 presentation buffer");
        if(composition_output){
            ComPtr<ID3D11RenderTargetView> output;
            checked(device->CreateRenderTargetView(back.Get(),nullptr,&output),"Cannot create transparent swapchain target");
            auto* render=output.Get();context->OMSetRenderTargets(1,&render,nullptr);
            context->OMSetBlendState(nullptr,nullptr,0xffffffff);
            const D3D11_VIEWPORT viewport{0,0,float(width),float(height),0,1};context->RSSetViewports(1,&viewport);
            const D3D11_RECT clip{0,0,LONG(width),LONG(height)};context->RSSetState(rasterizer.Get());context->RSSetScissorRects(1,&clip);
            context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            context->VSSetShader(text_vertex.Get(),nullptr,0);context->PSSetShader(composition_fragment.Get(),nullptr,0);
            auto* scene=composition_source.Get();context->PSSetShaderResources(1,1,&scene);context->Draw(6,0);
            ID3D11ShaderResourceView* empty=nullptr;context->PSSetShaderResources(1,1,&empty);context->OMSetRenderTargets(0,nullptr,nullptr);
        }else context->CopyResource(back.Get(),texture.Get());
        check_cancelled();
        checked(swapchain->Present(1,0),"Cannot present D3D11 canvas (device may have been removed)");
        ++statistics.presentations;previous=std::move(retained_frame);previous_scale=scale;committed=true;
    }
    PixelBuffer capture() {
        if (!texture) throw std::runtime_error("D3D11 canvas has not rendered");
        D3D11_TEXTURE2D_DESC desc{}; texture->GetDesc(&desc);
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM; desc.Usage=D3D11_USAGE_STAGING;
        desc.BindFlags=0; desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        checked(device->CreateTexture2D(&desc,nullptr,&staging),"Cannot allocate D3D11 capture storage");
        context->CopyResource(staging.Get(),texture.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        checked(context->Map(staging.Get(),0,D3D11_MAP_READ,0,&mapped),"Cannot read D3D11 canvas");
        PixelBuffer result{desc.Width,desc.Height,std::vector<std::uint8_t>(std::size_t(desc.Width)*desc.Height*4)};
        for (std::size_t y=0;y<desc.Height;++y) std::memcpy(result.rgba.data()+y*desc.Width*4,
            static_cast<const std::uint8_t*>(mapped.pData)+y*mapped.RowPitch,desc.Width*4);
        context->Unmap(staging.Get(),0); return result;
    }
};
PlatformCanvas::PlatformCanvas(void* parent,void*,Acceleration policy) : impl_(std::make_unique<Impl>()) {
    impl_->initialize(static_cast<HWND>(parent),policy);
}
PlatformCanvas::PlatformCanvas(ExternalDirect3DSwapChain target,Acceleration policy) : impl_(std::make_unique<Impl>()) {
    impl_->initialize(nullptr,policy,static_cast<IDXGISwapChain*>(target.swapchain),target.premultiplied_srgb);
}
PlatformCanvas::~PlatformCanvas()=default;
void PlatformCanvas::draw(const CanvasFrame& f,double s,double) { impl_->draw(f,s); }
void PlatformCanvas::draw(const CanvasFrame& f,double s,double,std::stop_token stop) { impl_->draw(f,s,stop); }
PixelBuffer PlatformCanvas::capture() { return impl_->capture(); }
GraphicsInfo PlatformCanvas::info() const { return impl_->statistics; }
bool PlatformCanvas::native_event(const void*) { return false; }
} // namespace ii::gui::detail
