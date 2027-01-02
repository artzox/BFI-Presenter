// vulkan/bfi_capture_vk.h -- frame capture for the Vulkan layer (1.0.80 t51; part of bfi_presenter_vk.cpp, inside namespace gvk).
// As the DX one (dx/bfi_capture.h), the same files: Ctrl+Shift+G, and 3 s later six game frames in a row are kept, each with the motion
// vectors and depth the game gave for it, the HUD capture's two copies where it has them, and what was held as HUD -- written to
// BFICapture_<date>_<time>_<n>.bfc beside the log, for tools/capture-test. Only the middle of the screen, or a lower corner
// (FrameCaptureArea). With frame generation the pictures alone, as presented after ReShade's effects.
// The copies go into buffers the processor can read, on the game's own command buffer at its present; the fence of each frame's slot
// tells when they are done.
namespace fcap
{
constexpr int kN = 6;
struct Part { VkBuffer b = VK_NULL_HANDLE; VkDeviceMemory m = VK_NULL_HANDLE; const uint8_t *p = nullptr; uint32_t x = 0, y = 0, w = 0, h = 0, W = 0, H = 0, bpp = 0; VkFormat fmt = VK_FORMAT_UNDEFINED; };
struct Frame { Part pic, mv, dp, hb, ha, held; GPush gp = {}; bool reset = false, done = false; uint32_t W = 0, H = 0, slot = 0; float uv[4] = {}; unsigned present = 0; double t = 0.0; };
struct Job { Frame f[kN]; int n = 0; DeviceData *d = nullptr; Swapchain *sc = nullptr; std::string head, base; double t0 = 0.0; };
static std::atomic<double> dueT{0.0};                    // when the capture starts (0 = none asked for)
static std::atomic<bool> writing{false};
static Job *job = nullptr;                               // the game's present thread only

static void Ask()                                        // the shortcut (presenter thread)
{
    if (writing.load() || dueT.load() > 0.0) return;
    dueT = Now() + 3.0; g_capBusyT = Now() + 12.0;
    MessageBeep(MB_OK);
    LOGI("BFI Presenter: frame capture: starts in 3 s");
}
static void Free(Job *j)
{
    for (int i = 0; i < kN; i++)
        for (Part *p : { &j->f[i].pic, &j->f[i].mv, &j->f[i].dp, &j->f[i].hb, &j->f[i].ha, &j->f[i].held })
        { if (p->b) j->d->DestroyBuffer(j->d->device, p->b, nullptr); if (p->m) j->d->FreeMemory(j->d->device, p->m, nullptr); }
    delete j;
}
// bytes a texel takes in a buffer (0: not one that is kept), and the DX number of the format, as the files have it
static uint32_t Texel(VkFormat f, int *dx)
{
    switch (f)
    {
    case VK_FORMAT_R8G8B8A8_UNORM: *dx = 28; return 4;  case VK_FORMAT_R8G8B8A8_SRGB: *dx = 29; return 4;
    case VK_FORMAT_B8G8R8A8_UNORM: *dx = 87; return 4;  case VK_FORMAT_B8G8R8A8_SRGB: *dx = 91; return 4;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32: *dx = 24; return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT: *dx = 10; return 8; case VK_FORMAT_R16G16B16A16_UNORM: *dx = 11; return 8;
    case VK_FORMAT_R16G16_SFLOAT: *dx = 34; return 4;   case VK_FORMAT_R16G16_UNORM: *dx = 35; return 4; case VK_FORMAT_R16G16_SNORM: *dx = 37; return 4;
    case VK_FORMAT_R32G32_SFLOAT: *dx = 16; return 8;   case VK_FORMAT_R32G32B32A32_SFLOAT: *dx = 2; return 16;
    case VK_FORMAT_D16_UNORM: case VK_FORMAT_D16_UNORM_S8_UINT: *dx = 55; return 2; case VK_FORMAT_R16_UNORM: *dx = 56; return 2; case VK_FORMAT_R16_SFLOAT: *dx = 54; return 2;
    case VK_FORMAT_X8_D24_UNORM_PACK32: case VK_FORMAT_D24_UNORM_S8_UINT: *dx = 41; return 4;       // (written as the float it stands for)
    case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_D32_SFLOAT_S8_UINT: *dx = 40; return 4; case VK_FORMAT_R32_SFLOAT: *dx = 41; return 4;
    default: *dx = 0; return 0;
    }
}
static void Rect(Part &p, const float *uv, const float *map)   // the texels of the kept part of the screen, by the vectors' or depth's map
{
    auto lim = [](float v, uint32_t m) { return (uint32_t)std::max(0.0f, std::min((float)m, v)); };
    p.x = lim(std::floor(uv[0] * map[0] + map[2]), p.W); p.y = lim(std::floor(uv[1] * map[1] + map[3]), p.H);
    p.w = lim(std::ceil(uv[2] * map[0] + map[2]), p.W) - p.x; p.h = lim(std::ceil(uv[3] * map[1] + map[3]), p.H) - p.y;
}
// The part of img (in layout L, and back to it) into a buffer of its own.
static bool Copy(DeviceData *d, VkCommandBuffer cb, VkImage img, VkFormat fmt, VkImageLayout L, Part &p)
{
    int dx; p.fmt = fmt; p.bpp = Texel(fmt, &dx);
    if (!p.bpp || !p.w || !p.h || !img) return false;
    VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; bi.size = (VkDeviceSize)p.w * p.h * p.bpp; bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (d->CreateBuffer(d->device, &bi, nullptr, &p.b) != VK_SUCCESS) { p.b = VK_NULL_HANDLE; return false; }
    VkMemoryRequirements mr; d->GetBufferMemoryRequirements(d->device, p.b, &mr);
    VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = mr.size;
    const VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, hv | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX) ai.memoryTypeIndex = FindMemType(d, mr.memoryTypeBits, hv);
    if (ai.memoryTypeIndex == UINT32_MAX || d->AllocateMemory(d->device, &ai, nullptr, &p.m) != VK_SUCCESS) { p.m = VK_NULL_HANDLE; return false; }
    void *q = nullptr;
    if (d->BindBufferMemory(d->device, p.b, p.m, 0) != VK_SUCCESS || d->MapMemory(d->device, p.m, 0, VK_WHOLE_SIZE, 0, &q) != VK_SUCCESS || !q) return false;
    p.p = (const uint8_t *)q;
    const bool depth = IsDepthFmt(fmt), keep = L == VK_IMAGE_LAYOUT_GENERAL;      // (GENERAL can be copied from as it is)
    const VkImageLayout S = keep ? L : VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkImageMemoryBarrier b = ImgBarrier(img, L, S, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    if (depth) b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (HasStencil(fmt) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy c = {};
    c.imageSubresource = { (VkImageAspectFlags)(depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT), 0, 0, 1 };
    c.imageOffset = { (int32_t)p.x, (int32_t)p.y, 0 }; c.imageExtent = { p.w, p.h, 1 };
    d->CmdCopyImageToBuffer(cb, img, S, p.b, 1, &c);
    std::swap(b.oldLayout, b.newLayout); b.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT; b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
    return true;
}
static void Pack(std::vector<uint8_t> &o, const Part &p, const char *what, std::string &head)
{
    if (!p.p) return;
    int dx; Texel(p.fmt, &dx);
    const bool depth = what[0] == 'd', held = !strcmp(what, "held"), pic = !depth && !held && what[0] != 'v';
    const bool ten = pic && dx == 24, low = p.fmt == VK_FORMAT_A2R10G10B10_UNORM_PACK32, eight = pic && p.bpp == 4 && !ten;
    const bool d24 = depth && (p.fmt == VK_FORMAT_X8_D24_UNORM_PACK32 || p.fmt == VK_FORMAT_D24_UNORM_S8_UINT);
    const int ch = pic ? 3 : depth || held ? 1 : 2, by = (depth && p.bpp >= 4) || (!pic && !held && (dx == 16 || dx == 2)) ? 4 : 2;
    std::vector<uint32_t> v((size_t)p.w * p.h * ch);
    const uint8_t *s = p.p; uint32_t *q = v.data();
    for (size_t i = 0; i < (size_t)p.w * p.h; i++, s += p.bpp, q += ch)
    {
        if (ten) { uint32_t t; memcpy(&t, s, 4); q[low ? 2 : 0] = t & 1023u; q[1] = (t >> 10) & 1023u; q[low ? 0 : 2] = (t >> 20) & 1023u; }
        else if (eight) { q[0] = s[0]; q[1] = s[1]; q[2] = s[2]; }
        else if (held) { uint16_t t; memcpy(&t, s + 6, 2); q[0] = t; }                       // (the motion's w: below -0.5 held as HUD)
        else if (d24) { uint32_t t; memcpy(&t, s, 4); const float z = (float)((double)(t & 0xFFFFFFu) / 16777215.0); memcpy(q, &z, 4); }
        else for (int k = 0; k < ch; k++) { if (by == 4) memcpy(&q[k], s + 4 * k, 4); else { uint16_t t; memcpy(&t, s + 2 * k, 2); q[k] = t; } }
    }
    const size_t at = o.size();
    bfipack::Pack(o, v, p.w, p.h, ch, by, pic);
    char t[200];
    snprintf(t, sizeof(t), "%s=%u,%u,%u,%u,%d,%d,%d,%d,%llu,%llu,%u,%u\n", what, p.x, p.y, p.w, p.h, ch, by, dx, pic ? 1 : 0, (unsigned long long)at, (unsigned long long)(o.size() - at), p.W, p.H);
    head += t;
}
static DWORD WINAPI Write(void *arg)
{
    Job *j = (Job *)arg;
    const double t0 = Now();
    int ok = 0; double mb = 0.0;
    for (int i = 0; i < j->n; i++)
    {
        const Frame &f = j->f[i];
        std::string h = j->head;
        char t[700];
        snprintf(t, sizeof(t), "frame=%d,%d,%u,%.3f\nsize=%u,%u\nuv=%.9g,%.9g,%.9g,%.9g\nmvScale=%.9g,%.9g\nmvMap=%.9g,%.9g,%.9g,%.9g\ndMap=%.9g,%.9g,%.9g,%.9g\n"
                 "mvInvalid=%.9g\nflags=%u\ndilAhead=%.4g\nreset=%d\n", i, j->n, f.present, (f.t - j->f[0].t) * 1000.0, f.W, f.H, f.uv[0], f.uv[1], f.uv[2], f.uv[3],
                 f.gp.mvScale[0], f.gp.mvScale[1], f.gp.mvMap[0], f.gp.mvMap[1], f.gp.mvMap[2], f.gp.mvMap[3], f.gp.dMap[0], f.gp.dMap[1], f.gp.dMap[2], f.gp.dMap[3],
                 f.gp.mvInvalid, f.gp.flags, f.gp.dilAhead, f.reset ? 1 : 0);
        h += t;
        std::vector<uint8_t> o;
        Pack(o, f.pic, "picture", h); Pack(o, f.mv, "vectors", h); Pack(o, f.dp, "depth", h); Pack(o, f.hb, "nohud", h); Pack(o, f.ha, "withhud", h); Pack(o, f.held, "held", h);
        const std::string path = j->base + "_" + std::to_string(i + 1) + ".bfc";
        FILE *fp = fopen(path.c_str(), "wb");
        if (!fp) { LOGW("BFI Presenter: frame capture: %s can't be made (error %lu)", path.c_str(), GetLastError()); break; }
        char first[40]; snprintf(first, sizeof(first), "BFC1 %llu\n", (unsigned long long)h.size());
        const bool w = fwrite(first, 1, strlen(first), fp) == strlen(first) && fwrite(h.data(), 1, h.size(), fp) == h.size() && fwrite(o.data(), 1, o.size(), fp) == o.size();
        if (fclose(fp) != 0 || !w) break;
        ok++; mb += o.size() / 1048576.0;
    }
    g_capBusyT = Now();
    if (ok == j->n) { LOGI("BFI Presenter: frame capture: %d frames written, %.0f MB, %.1f s (%s_1.bfc ...)", ok, mb, Now() - t0, j->base.c_str()); MessageBeep(MB_ICONASTERISK); }
    else { LOGW("BFI Presenter: frame capture: only %d of %d frames could be written (%s)", ok, j->n, j->base.c_str()); MessageBeep(MB_ICONHAND); }
    Free(j);
    writing = false;
    return 0;
}
// The frames kept so far are of no use: let go once the graphics card is past them (`ended`), or now (the queues are idle)
static bool ended = false;
static void GiveUp(const char *why, bool idle = false)
{
    LOGW("BFI Presenter: frame capture: not made -- %s", why);
    MessageBeep(MB_ICONHAND);
    dueT = 0.0; g_capBusyT = Now();
    if (job && (idle || job->n == 0)) { Free(job); job = nullptr; }
    ended = job != nullptr;
}
static bool Start(DeviceData *d, Swapchain *sc)          // the first frame: a new job
{
    if (job) return job->d == d && job->sc == sc;
    job = new Job; job->d = d; job->sc = sc;
    SYSTEMTIME lt; GetLocalTime(&lt);
    char t[400];
    snprintf(t, sizeof(t), "BFICapture_%04u%02u%02u_%02u%02u%02u", lt.wYear, lt.wMonth, lt.wDay, lt.wHour, lt.wMinute, lt.wSecond);
    job->base = g_outDir + t;
    int dx; Texel(sc->format, &dx);
    snprintf(t, sizeof(t), "version=%s\napi=13\nformat=%d\nfg=%d\nset=dilation %.2f,auto %d,contact %d,ease %.2f %d,ahead %.2f,edge %d,interpolation %d,halfway %d,splat %d\n", BFI_VERSION, dx,
             g_vkFgFactor.load() > 1 ? 1 : 0, DilateUsed(), g_shared.warpDilAuto, g_shared.warpContact, g_shared.warpEaseStr, g_shared.warpEaseNoFg, g_shared.warpMax, g_shared.warpEdge,
             g_shared.warpInterp, g_shared.warpHalf, g_shared.warpInterpSplat);
    job->head = t;
    return true;
}
static bool Picture(DeviceData *d, Swapchain *sc, uint32_t s, VkCommandBuffer cb, Frame &f)
{
    f.t = Now(); f.W = sc->extent.width; f.H = sc->extent.height; f.slot = s; f.present = (unsigned)job->n;
    Part &p = f.pic;
    p.W = f.W; p.H = f.H; p.w = std::min(std::max(64u, f.W / 2) & ~1u, f.W); p.h = std::min(std::max(64u, f.H * 3 / 5) & ~1u, f.H);
    p.x = (f.W - p.w) / 2 & ~1u; p.y = (f.H - p.h) / 2 & ~1u;
    const int a = g_shared.capArea;
    if (a == 1) p.x = (f.W - p.w) & ~1u; else if (a == 2) p.x = 0;
    if (a) p.y = (f.H - p.h) & ~1u;
    f.uv[0] = (float)p.x / f.W; f.uv[1] = (float)p.y / f.H; f.uv[2] = (float)(p.x + p.w) / f.W; f.uv[3] = (float)(p.y + p.h) / f.H;
    return Copy(d, cb, sc->stage[s], sc->format, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, p);
}
static bool Due() { const double due = dueT.load(); return due > 0.0 && Now() >= due && !ended && (!job || job->n < kN); }
static void Kept(bool ok)
{
    job->n++;
    if (!ok) GiveUp("a texture couldn't be read (its format or memory)");
    else if (job->n == kN) { job->t0 = Now(); }
}
// Every present of the game, first thing: slot s's own fence was waited for, its frame before is done.
static void Watch(DeviceData *d, Swapchain *sc, uint32_t s, VkCommandBuffer cb)
{
    if (job && job->sc == sc)
    {
        bool all = true;
        for (int i = 0; i < job->n; i++)
        {
            Frame &f = job->f[i];
            if (!f.done) f.done = f.slot == s || d->GetFenceStatus(d->device, sc->copyFence[f.slot]) == VK_SUCCESS;
            all = all && f.done;
        }
        if (ended) { if (all) { Free(job); job = nullptr; ended = false; } return; }
        if (job->n >= kN)
        {
            if (!all) { if (Now() - job->t0 > 10.0) GiveUp("the copies don't finish"); return; }
            Job *j = job; job = nullptr; dueT = 0.0; writing = true;
            HANDLE h = CreateThread(nullptr, 0, Write, j, 0, nullptr);
            if (h) { SetThreadPriority(h, THREAD_PRIORITY_BELOW_NORMAL); CloseHandle(h); }
            else { LOGW("BFI Presenter: frame capture: its writer could not be started"); Free(j); writing = false; }
            return;
        }
    }
    if (!Due()) return;
    if (g_vkFgFactor.load() > 1 && (!job || !job->f[0].mv.b))
    {
        if (!Start(d, sc)) return;
        Frame &f = job->f[job->n];
        Kept(Picture(d, sc, s, cb, f));
        return;
    }
    if (Now() < dueT.load() + 3.0) return;
    GiveUp("it needs frame warp on, using the game's own motion (DLSS running)");
}
// This frame's motion was just written (GENERAL), the HUD marked in it. before, after: the HUD capture's copies of this frame, or none.
static void Record(DeviceData *d, Swapchain *sc, uint32_t s, VkCommandBuffer cb, const Entry &e, const GPush &gp, const Img *before, const Img *after)
{
    if (!Due() || g_vkFgFactor.load() > 1 || !Start(d, sc)) return;
    const VkImageLayout R = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    Frame &f = job->f[job->n];
    bool ok = Picture(d, sc, s, cb, f);
    f.gp = gp; f.reset = e.reset;
    f.mv.W = e.mv.w; f.mv.H = e.mv.h; Rect(f.mv, f.uv, gp.mvMap); ok = ok && Copy(d, cb, e.mv.img, e.mv.fmt, R, f.mv);
    if (ok && e.hasDepth) { f.dp.W = e.dp.w; f.dp.H = e.dp.h; Rect(f.dp, f.uv, gp.dMap); ok = Copy(d, cb, e.dp.img, e.dp.fmt, R, f.dp); }
    int dx;
    if (ok && before && after && Texel(before->fmt, &dx))
        for (int k = 0; k < 2 && ok; k++)
        {
            const Img &i = k ? *after : *before; Part &p = k ? f.ha : f.hb; const float map[4] = { (float)i.w, (float)i.h, 0.0f, 0.0f };
            p.W = i.w; p.H = i.h; Rect(p, f.uv, map); ok = Copy(d, cb, i.img, i.fmt, R, p);
        }
    if (ok) { const float map[4] = { (float)sc->gW, (float)sc->gH, 0.0f, 0.0f }; f.held.W = sc->gW; f.held.H = sc->gH; Rect(f.held, f.uv, map); ok = Copy(d, cb, sc->gFlow[s], VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_LAYOUT_GENERAL, f.held); }
    Kept(ok);
}
static void Drop(Swapchain *sc) { if (job && job->sc == sc) { if (ended) { Free(job); job = nullptr; ended = false; } else GiveUp("the game remade its swap chain", true); } }   // (the queues are idle)
static void End() { const double t = Now(); while (writing.load() && Now() - t < 15.0) Sleep(5); }          // the device goes: what is being written first
} // namespace fcap
