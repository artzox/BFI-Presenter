// vulkan/bfi_lens_vk.h -- included in bfi_presenter_vk.cpp (namespace gvk): the lens of common/bfi_lens.h (1.0.80 t47, as dx/bfi_lens12.h).
//
// One map, from the frame before ReShade's effects to the finished picture: the game's HUD, its vectors and what stands still are all
// where they were before the effects. Recorded into the command buffer that copies the game's frame, at its present.
namespace lensvk
{
struct Buf { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; void *p = nullptr; };
struct Push { uint32_t w, h, fmt, pad; };
constexpr int kMaps = 4;                                  // the map's buffers in turn: one the graphics card still reads isn't written
static lens::Watch w;
static Swapchain *of = nullptr;
static VkDescriptorSetLayout dslL = VK_NULL_HANDLE, dslB = VK_NULL_HANDLE; static VkPipelineLayout plL = VK_NULL_HANDLE, plB = VK_NULL_HANDLE;
static VkPipeline psoL = VK_NULL_HANDLE, psoB = VK_NULL_HANDLE; static VkSampler smp = VK_NULL_HANDLE; static VkDescriptorPool pool = VK_NULL_HANDLE;
static VkDescriptorSet setL[kStage] = {}, setB[kStage] = {};
static VkImageView cleanView = VK_NULL_HANDLE;
static Buf back, bent, map[kMaps], zero;
static int cur = -1, step = 0, atSlot = -1;              // step: 0 idle, 1 being copied, 2 compared by the thread
static bool failed = false;

static void Free(DeviceData *d, Buf &x) { if (x.b) d->DestroyBuffer(d->device, x.b, nullptr); if (x.m) d->FreeMemory(d->device, x.m, nullptr); x = Buf(); }
static bool Make(DeviceData *d, Buf &x, VkDeviceSize n, VkBufferUsageFlags use, bool host)
{
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bi.size = n; bi.usage = use;
    if (d->CreateBuffer(d->device, &bi, nullptr, &x.b) != VK_SUCCESS) return false;
    VkMemoryRequirements mr; d->GetBufferMemoryRequirements(d->device, x.b, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = mr.size;
    const VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, host ? hv | VK_MEMORY_PROPERTY_HOST_CACHED_BIT : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, host ? hv : 0);
    return ai.memoryTypeIndex != UINT32_MAX && d->AllocateMemory(d->device, &ai, nullptr, &x.m) == VK_SUCCESS && d->BindBufferMemory(d->device, x.b, x.m, 0) == VK_SUCCESS &&
           (!host || (d->MapMemory(d->device, x.m, 0, VK_WHOLE_SIZE, 0, &x.p) == VK_SUCCESS && x.p));
}
static int Fmt(VkFormat f)
{
    switch (f)
    {
    case VK_FORMAT_R8G8B8A8_UNORM: return 0; case VK_FORMAT_B8G8R8A8_UNORM: return 1; case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return 2; case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return 3;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 4; case VK_FORMAT_R8G8B8A8_SRGB: return 8; case VK_FORMAT_B8G8R8A8_SRGB: return 9; default: return -1;
    }
}
// The swap chain's images are about to go (the queues are idle)
static void Drop(DeviceData *d, Swapchain *sc)
{
    if (of != sc) return;
    w.Reset(); step = 0; cur = -1; atSlot = -1; of = nullptr;
    if (cleanView) d->DestroyImageView(d->device, cleanView, nullptr);
    cleanView = VK_NULL_HANDLE;
    Free(d, back); Free(d, bent);
}
static bool On(Swapchain *sc) { return g_shared.hudLens && !failed && of == sc && cur >= 0 && w.one[0].r == 2; }
// For the game's vectors: the map's buffer, or one of zeros
static VkBuffer MapBuf(DeviceData *d, Swapchain *sc)
{
    if (!zero.b) { if (!Make(d, zero, lens::PW * lens::PH * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true)) { failed = true; return VK_NULL_HANDLE; } memset(zero.p, 0, lens::PW * lens::PH * 4); }
    return On(sc) ? map[cur].b : zero.b;
}
static bool Ensure(DeviceData *d)
{
    if (psoL && psoB) return true;
    if (failed || !d->CreateComputePipelines || !d->CmdDispatch || !d->CmdCopyBufferToImage) return false;
    VkDevice dv = d->device;
    VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; si.magFilter = si.minFilter = VK_FILTER_NEAREST; si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    bool ok = d->CreateSampler(dv, &si, nullptr, &smp) == VK_SUCCESS;
    for (int k = 0; ok && k < 2; k++)
    {
        VkDescriptorSetLayoutBinding b[3] = {};
        for (uint32_t i = 0; i < 3; i++) { b[i].binding = i; b[i].descriptorCount = 1; b[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; b[i].descriptorType = i == 0 || (i == 1 && k == 0) ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; }
        VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; li.bindingCount = 3; li.pBindings = b;
        VkDescriptorSetLayout &dl = k ? dslB : dslL; VkPipelineLayout &p = k ? plB : plL;
        ok = d->CreateDescriptorSetLayout(dv, &li, nullptr, &dl) == VK_SUCCESS;
        VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Push) };
        VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; pi.setLayoutCount = 1; pi.pSetLayouts = &dl; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
        ok = ok && d->CreatePipelineLayout(dv, &pi, nullptr, &p) == VK_SUCCESS;
        VkShaderModule m = ok ? (k ? MakeShader(d, kLensBendSpv, sizeof(kLensBendSpv)) : MakeShader(d, kLensLookSpv, sizeof(kLensLookSpv))) : VK_NULL_HANDLE;
        if (m) (k ? psoB : psoL) = MakeComputePipeline(d, p, m);
        ok = ok && (k ? psoB : psoL) != VK_NULL_HANDLE;
    }
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 3 * kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 * kStage } };
    VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; dp.maxSets = 2 * kStage; dp.poolSizeCount = 2; dp.pPoolSizes = ps;
    ok = ok && d->CreateDescriptorPool(dv, &dp, nullptr, &pool) == VK_SUCCESS;
    for (int k = 0; ok && k < 2; k++)
    {
        VkDescriptorSetLayout l[kStage]; for (auto &x : l) x = k ? dslB : dslL;
        VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO }; ai.descriptorPool = pool; ai.descriptorSetCount = kStage; ai.pSetLayouts = l;
        ok = d->AllocateDescriptorSets(dv, &ai, k ? setB : setL) == VK_SUCCESS;
    }
    if (!ok) { failed = true; LOGW("BFI Presenter: a lens in the finished picture is not looked for: its passes could not be made (Vulkan)"); }
    return ok;
}
static void Write(DeviceData *d, VkDescriptorSet s, uint32_t at, VkImageView v, VkBuffer b)
{
    VkDescriptorImageInfo ii = { smp, v, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL }; VkDescriptorBufferInfo bi = { b, 0, VK_WHOLE_SIZE };
    VkWriteDescriptorSet x = { VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }; x.dstSet = s; x.dstBinding = at; x.descriptorCount = 1;
    x.descriptorType = v ? VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; if (v) x.pImageInfo = &ii; else x.pBufferInfo = &bi;
    d->UpdateDescriptorSets(d->device, 1, &x, 0, nullptr);
}
static void Clean(DeviceData *d, Swapchain *sc, VkCommandBuffer cb, bool read)       // the frame from before the effects: to be sampled, and back
{
    const VkImageLayout a = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, b = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkImageMemoryBarrier x = read ? ImgBarrier(sc->clean, a, b, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT) : ImgBarrier(sc->clean, b, a, 0, VK_ACCESS_TRANSFER_READ_BIT);
    d->CmdPipelineBarrier(cb, read ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, read ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &x);
}
static void Dispatch(DeviceData *d, VkCommandBuffer cb, VkPipeline p, VkPipelineLayout l, VkDescriptorSet s, const Push &c)
{
    d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, p); d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, l, 0, 1, &s, 0, nullptr);
    d->CmdPushConstants(cb, l, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(c), &c); d->CmdDispatch(cb, (c.w + 7) / 8, (c.h + 7) / 8, 1);
}
static void Barrier(DeviceData *d, VkCommandBuffer cb, VkPipelineStageFlags s0, VkAccessFlags a0, VkPipelineStageFlags s1, VkAccessFlags a1)
{
    VkMemoryBarrier m = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; m.srcAccessMask = a0; m.dstAccessMask = a1;
    d->CmdPipelineBarrier(cb, s0, s1, 0, 1, &m, 0, nullptr, 0, nullptr);
}
// The finished frame was just copied into slot s, `clean` holds this frame from before the effects
static void Look(DeviceData *d, Swapchain *sc, VkCommandBuffer cb, uint32_t s)
{
    if (failed || !g_shared.hudLens) return;
    if (of != sc)
    {
        if (of) return;                                  // (another swap chain's: the first keeps it)
        const uint32_t W = sc->extent.width, H = sc->extent.height;
        if (W < 900 || H < 500 || Fmt(sc->format) < 0 || !Ensure(d)) return;
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = sc->clean; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = sc->format; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (d->CreateImageView(d->device, &vi, nullptr, &cleanView) != VK_SUCCESS || !Make(d, back, (VkDeviceSize)(W / 2) * (H / 2) * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true)) { failed = true; return; }
        of = sc; w.W = (int)W / 2; w.H = (int)H / 2;
    }
    if (step == 2)
    {
        if (!w.done.load()) return;
        step = 0;
        if (w.Finish(Now()) & 1)
        {
            const int n = (cur + 1) % kMaps;
            if (!map[n].b && !Make(d, map[n], lens::PW * lens::PH * 4, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true)) { failed = true; return; }
            w.Pack(0, (float *)map[n].p); cur = n;
        }
        return;
    }
    if (step == 1)
    {
        if ((int)s != atSlot && d->GetFenceStatus(d->device, sc->copyFence[atSlot]) != VK_SUCCESS) return;    // (this slot's own: waited for before it is written again)
        if (!w.Start(back.p, (size_t)w.W * 4, 2, 1)) { failed = true; step = 0; return; }
        step = 2;
        return;
    }
    if (Now() < w.nextT) return;
    Write(d, setL[s], 0, sc->stageView[s], VK_NULL_HANDLE); Write(d, setL[s], 1, cleanView, VK_NULL_HANDLE); Write(d, setL[s], 2, VK_NULL_HANDLE, back.b);
    Barrier(d, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    Clean(d, sc, cb, true);
    Dispatch(d, cb, psoL, plL, setL[s], { (uint32_t)w.W, (uint32_t)w.H, (uint32_t)Fmt(sc->format), 0 });
    Clean(d, sc, cb, false);
    Barrier(d, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
    step = 1; atSlot = (int)s;
}
// The frame from before the effects bent as the finished picture is, into slot s's own image (left ready to be sampled). false: to be copied as it is
static bool Bend(DeviceData *d, Swapchain *sc, VkCommandBuffer cb, uint32_t s)
{
    if (!On(sc) || !cleanView) return false;
    const uint32_t W = sc->extent.width, H = sc->extent.height; const int f = Fmt(sc->format);
    if (!bent.b && !Make(d, bent, (VkDeviceSize)W * H * ((f & 7) == 4 ? 8 : 4), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, false)) { failed = true; return false; }
    Write(d, setB[s], 0, cleanView, VK_NULL_HANDLE); Write(d, setB[s], 1, VK_NULL_HANDLE, map[cur].b); Write(d, setB[s], 2, VK_NULL_HANDLE, bent.b);
    Barrier(d, cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT);   // (the frame before's copy out of the buffer)
    Clean(d, sc, cb, true);
    Dispatch(d, cb, psoB, plB, setB[s], { W, H, (uint32_t)f, 0 });
    Clean(d, sc, cb, false);
    Barrier(d, cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    VkImageMemoryBarrier b = ImgBarrier(sc->pre[s], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy c = {}; c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; c.imageExtent = { W, H, 1 };
    d->CmdCopyBufferToImage(cb, bent.b, sc->pre[s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    b = ImgBarrier(sc->pre[s], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    return true;
}
}
