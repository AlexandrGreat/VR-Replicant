// The crosshair in a frame shaped to the lenses. A pixel of the game picture is narrower than it is high there, so
// the crosshair looks squeezed; it is drawn with a screen matrix of its own, which widens it around the middle of the
// screen. It is four pieces in a row of one interface draw, and the game puts enemy bars and target marks into the
// same draw, before or after it, their number changing all the time. So a small program on the graphics card looks
// for the four pieces in the very vertices about to be drawn and splits the draw in three: before, crosshair, after.
// Nothing is read back, so nothing waits and nothing lags. Included by vr_replicant_hud.h.
#pragma once

constexpr UINT kMostIndices = 3000;

const char* kAimShader = R"(
cbuffer Call : register(b0) { uint count; uint start; uint bytes; uint unused; };
ByteAddressBuffer vertices : register(t0);
ByteAddressBuffer indices : register(t1);   // 16 bit, those of this draw only
RWByteAddressBuffer draws : register(u0);   // three sets of indirect draw arguments

void Arguments(uint at, uint number, uint first) {
    draws.Store4(at, uint4(number, number ? 1 : 0, first, 0));
    draws.Store(at + 16, 0);
}

[numthreads(1, 1, 1)]
void CS() {
    // middles of the arms: below, left, right, above
    static const float2 places[4] = {float2(960, 507), float2(913, 460), float2(1007, 460), float2(960, 413)};
    uint found = 0, run = 0;
    int aim = -1;
    [loop] for (uint piece = 0; piece < count / 6 && aim < 0; ++piece) {
        float2 low = 1e9, high = -1e9;
        [loop] for (uint corner = 0; corner < 6; ++corner) {
            uint i = piece * 6 + corner;
            uint pair = indices.Load((i / 2) * 4);
            uint v = (i & 1) ? pair >> 16 : pair & 0xFFFF;
            if ((v + 1) * 72 > bytes) continue;
            float2 position = asfloat(vertices.Load2(v * 72));
            low = min(low, position);
            high = max(high, position);
        }
        float2 middle = (low + high) * 0.5, size = high - low;
        uint here = 0;
        [unroll] for (uint place = 0; place < 4; ++place)
            if (all(abs(middle - places[place]) < 14) && all(size < 110)) here = 1u << place;
        if (here == 0 || (found & here) != 0) { found = 0; run = 0; }
        if (here != 0) { found |= here; ++run; }
        if (run == 4 && found == 15) aim = int(piece - 3) * 6;
    }
    if (aim < 0) {
        Arguments(0, count, start);
        Arguments(20, 0, 0);
        Arguments(40, 0, 0);
    } else {
        Arguments(0, aim, start);
        Arguments(20, 24, start + aim);
        Arguments(40, count - aim - 24, start + aim + 24);
    }
}
)";

struct AimTools {  // on the game's device, used by its immediate context only
    int ready;     // 0 not tried, 1 works, -1 failed
    ID3D11ComputeShader* shader;
    ID3D11Buffer* constants;
    ID3D11Buffer* indices;
    ID3D11ShaderResourceView* index_view;
    ID3D11Buffer* vertices;
    ID3D11ShaderResourceView* vertex_view;
    UINT vertex_bytes;
    ID3D11Buffer* draws;
    ID3D11UnorderedAccessView* draws_view;
};
AimTools g_aim;

bool RawBuffer(ID3D11Device* device, UINT bytes, ID3D11Buffer** buffer, ID3D11ShaderResourceView** view) {
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = bytes;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_SHADER_RESOURCE_VIEW_DESC how{};
    how.Format = DXGI_FORMAT_R32_TYPELESS;
    how.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
    how.BufferEx.NumElements = bytes / 4;
    how.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
    return SUCCEEDED(device->CreateBuffer(&desc, nullptr, buffer))
           && SUCCEEDED(device->CreateShaderResourceView(*buffer, &how, view));
}

bool CreateAim(ID3D11Device* device) {
    HMODULE library = LoadLibraryW(L"d3dcompiler_47.dll");
    auto compile = library ? reinterpret_cast<pD3DCompile>(GetProcAddress(library, "D3DCompile")) : nullptr;
    if (!compile) return false;
    ID3DBlob *code = nullptr, *errors = nullptr;
    bool ok = SUCCEEDED(compile(kAimShader, strlen(kAimShader), nullptr, nullptr, nullptr, "CS", "cs_5_0", 0, 0, &code, &errors))
              && SUCCEEDED(device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, &g_aim.shader));
    if (code) code->Release();
    if (errors) {
        if (!ok) Log(static_cast<const char*>(errors->GetBufferPointer()));
        errors->Release();
    }
    D3D11_BUFFER_DESC constants{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    ok = ok && SUCCEEDED(device->CreateBuffer(&constants, nullptr, &g_aim.constants));
    ok = ok && RawBuffer(device, kMostIndices * 2, &g_aim.indices, &g_aim.index_view);
    D3D11_BUFFER_DESC draws{};
    draws.ByteWidth = 60;
    draws.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
    draws.MiscFlags = D3D11_RESOURCE_MISC_DRAWINDIRECT_ARGS | D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    D3D11_UNORDERED_ACCESS_VIEW_DESC how{};
    how.Format = DXGI_FORMAT_R32_TYPELESS;
    how.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
    how.Buffer.NumElements = 15;
    how.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
    return ok && SUCCEEDED(device->CreateBuffer(&draws, nullptr, &g_aim.draws))
           && SUCCEEDED(device->CreateUnorderedAccessView(g_aim.draws, &how, &g_aim.draws_view));
}

// fills g_aim.draws for the draw about to be made; false: draw it as usual
bool SplitAtAim(ID3D11Device* device, ID3D11DeviceContext* context, UINT count, UINT start) {
    if (!g_aim.ready) {
        g_aim.ready = CreateAim(device) ? 1 : -1;
        if (g_aim.ready < 0) Log("Crosshair: cannot be widened");
    }
    if (g_aim.ready < 0) return false;
    ID3D11Buffer *vertices = nullptr, *indices = nullptr;
    UINT stride = 0, offset = 0, index_offset = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    context->IAGetVertexBuffers(0, 1, &vertices, &stride, &offset);
    context->IAGetIndexBuffer(&indices, &format, &index_offset);
    bool ok = vertices && indices && format == DXGI_FORMAT_R16_UINT && !offset;
    if (ok) {
        D3D11_BUFFER_DESC size, pieces;
        vertices->GetDesc(&size);
        indices->GetDesc(&pieces);
        const UINT from = index_offset + start * 2;
        ok = size.ByteWidth <= 32u << 20 && size.ByteWidth % 4 == 0 && from + count * 2 <= pieces.ByteWidth;
        if (ok && g_aim.vertex_bytes != size.ByteWidth) {
            if (g_aim.vertex_view) { g_aim.vertex_view->Release(); g_aim.vertex_view = nullptr; }
            if (g_aim.vertices) { g_aim.vertices->Release(); g_aim.vertices = nullptr; }
            ok = RawBuffer(device, size.ByteWidth, &g_aim.vertices, &g_aim.vertex_view);
            g_aim.vertex_bytes = ok ? size.ByteWidth : 0;
        }
        if (ok) {
            const D3D11_BOX all{0, 0, 0, size.ByteWidth, 1, 1}, mine{from, 0, 0, from + count * 2, 1, 1};
            context->CopySubresourceRegion(g_aim.vertices, 0, 0, 0, 0, vertices, 0, &all);
            context->CopySubresourceRegion(g_aim.indices, 0, 0, 0, 0, indices, 0, &mine);
            const UINT draw[4] = {count, start, size.ByteWidth, 0};
            context->UpdateSubresource(g_aim.constants, 0, nullptr, draw, 0, 0);
        }
    }
    if (vertices) vertices->Release();
    if (indices) indices->Release();
    if (!ok) return false;

    // the game's compute state is put back as it was
    ID3D11ComputeShader* shader = nullptr;
    ID3D11ShaderResourceView* views[2] = {};
    ID3D11UnorderedAccessView* output = nullptr;
    ID3D11Buffer* constants = nullptr;
    context->CSGetShader(&shader, nullptr, nullptr);
    context->CSGetShaderResources(0, 2, views);
    context->CSGetUnorderedAccessViews(0, 1, &output);
    context->CSGetConstantBuffers(0, 1, &constants);
    ID3D11ShaderResourceView* mine[2] = {g_aim.vertex_view, g_aim.index_view};
    context->CSSetShader(g_aim.shader, nullptr, 0);
    context->CSSetShaderResources(0, 2, mine);
    context->CSSetUnorderedAccessViews(0, 1, &g_aim.draws_view, nullptr);
    context->CSSetConstantBuffers(0, 1, &g_aim.constants);
    context->Dispatch(1, 1, 1);
    const UINT keep = ~0u;
    context->CSSetUnorderedAccessViews(0, 1, &output, &keep);
    context->CSSetShaderResources(0, 2, views);
    context->CSSetShader(shader, nullptr, 0);
    context->CSSetConstantBuffers(0, 1, &constants);
    if (shader) shader->Release();
    for (ID3D11ShaderResourceView* view : views)
        if (view) view->Release();
    if (output) output->Release();
    if (constants) constants->Release();
    return true;
}
