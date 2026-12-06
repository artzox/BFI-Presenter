// ============================================================================
// BFI Presenter -- HUD probe for the Vulkan layer (1.0.60 test): "Log how the game draws its HUD" in the settings window
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// As the DX one (dx/bfi_hudprobe.h): when asked, it records what the game's command buffers of 3 frames, a second
// apart, do with its swap chain images and images their size -- render passes / dynamic rendering begun (the first
// colour attachment), draws, clears, copies and blits -- in the order they are submitted, and writes it to the log.
// Nothing is changed. The layer hands the game these command entry points always; while no probe runs they pass straight
// through. Images, views and framebuffers are followed from the start (one made before the press would be unknown).
// ============================================================================
#pragma once
#include <unordered_map>

// 1.0.60: the HUD capture (bfi_hudcap_vk.h) follows the same entry points
namespace hcv
{
static bool Want();
static void OnImage(VkImage im, const VkImageCreateInfo *ci);
static void OnView(VkImageView v, const VkImageViewCreateInfo *ci);
static void RpBegin(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi);
static void RBegin(VkCommandBuffer cb, const VkRenderingInfo *ri);
static void Draw(VkCommandBuffer cb, uint32_t n, bool indexed);
}

namespace vhp
{
static std::atomic<int> armed{0};                  // 0 off, 1 buffers recorded (discarded), 2 collected
static std::atomic<int> left{0};
static std::atomic<int> done{0};
static std::mutex lk;
static double t0 = 0.0, nextT = 0.0;
static DeviceData *dev = nullptr;                  // the device the hooks below call on (the game's: one)

struct Img { uint32_t w, h; int fmt; };
struct Ev { uint8_t kind; uint32_t a, b; int tgt; };
// kind: 1 rendering begun (a attachments, tgt the first), 2 draw (a vertices, b instances), 3 indexed draw (a indices,
// b instances), 4 indirect (a count), 5 clear (tgt), 6 copy (a source tgt, tgt destination), 7 blit, 9 dispatch
struct CbRec { std::vector<Ev> ev; int cur = -1; };
static std::unordered_map<uint64_t, Img> imgs;                     // VkImage -> size, format
static std::unordered_map<uint64_t, uint64_t> views;               // VkImageView -> VkImage
static std::unordered_map<uint64_t, std::vector<uint64_t>> fbs;    // VkFramebuffer -> its views (not imageless)
static std::unordered_map<VkCommandBuffer, CbRec> cbs;
static std::vector<std::pair<int, std::vector<Ev>>> frame;
static std::vector<uint64_t> table;                                 // images seen, by number
static uint64_t bb[8] = {};                                         // the game's swap chain images (the layer's stand-ins)
static uint32_t nbb = 0, bbW = 0, bbH = 0;
static int submitted = 0;

static inline bool On() { return armed.load(std::memory_order_relaxed) != 0; }
// the device the command entry points pass to: one game device (it made images through the layer), else looked up
static inline DeviceData *D(VkCommandBuffer cb) { DeviceData *d = dev; return d ? d : GetDev(Key(cb)); }

static int Tgt(uint64_t im)
{
    if (!im) return -1;
    for (uint32_t i = 0; i < nbb; i++) if (bb[i] == im) return 100 + (int)i;
    for (size_t i = 0; i < table.size(); i++) if (table[i] == im) return (int)i;
    if (!imgs.count(im)) return -2;
    table.push_back(im);
    return (int)table.size() - 1;
}
static int TgtView(uint64_t v) { auto it = views.find(v); return it == views.end() ? -3 : Tgt(it->second); }
static void Push(VkCommandBuffer cb, const Ev &e) { CbRec &r = cbs[cb]; if (r.ev.size() < 6000) r.ev.push_back(e); }

// ---- always: what images, views and framebuffers there are
static VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice d, const VkImageCreateInfo *ci, const VkAllocationCallbacks *a, VkImage *out)
{
    DeviceData *dd = GetDev(Key(d));
    // 1.0.60 HUD capture: the game's colour targets can be copied from (the frame before and after its HUD); not the
    // transient ones (only attachment uses are allowed with that)
    VkImageCreateInfo c2;
    if (hcv::Want() && ci && ci->imageType == VK_IMAGE_TYPE_2D && (ci->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) &&
        !(ci->usage & (VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) && ci->samples == VK_SAMPLE_COUNT_1_BIT)
    { c2 = *ci; c2.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; ci = &c2; }
    const VkResult r = dd->CreateImage(d, ci, a, out);
    if (r == VK_SUCCESS && ci && out) hcv::OnImage(*out, ci);
    if (r == VK_SUCCESS && ci && out && ci->imageType == VK_IMAGE_TYPE_2D)
    {
        std::lock_guard<std::mutex> l(lk);
        if (!dev) dev = dd;
        if (imgs.size() < 200000) imgs[(uint64_t)*out] = { ci->extent.width, ci->extent.height, (int)ci->format };
    }
    return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice d, VkImage im, const VkAllocationCallbacks *a)
{
    { std::lock_guard<std::mutex> l(lk); imgs.erase((uint64_t)im); }
    GetDev(Key(d))->DestroyImage(d, im, a);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateImageView(VkDevice d, const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *a, VkImageView *out)
{
    const VkResult r = GetDev(Key(d))->CreateImageView(d, ci, a, out);
    if (r == VK_SUCCESS && ci && out) hcv::OnView(*out, ci);
    if (r == VK_SUCCESS && ci && out)
    {
        std::lock_guard<std::mutex> l(lk);
        if (views.size() < 400000) views[(uint64_t)*out] = (uint64_t)ci->image;
    }
    return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyImageView(VkDevice d, VkImageView v, const VkAllocationCallbacks *a)
{
    { std::lock_guard<std::mutex> l(lk); views.erase((uint64_t)v); }
    GetDev(Key(d))->DestroyImageView(d, v, a);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateFramebuffer(VkDevice d, const VkFramebufferCreateInfo *ci, const VkAllocationCallbacks *a, VkFramebuffer *out)
{
    const VkResult r = GetDev(Key(d))->CreateFramebuffer(d, ci, a, out);
    if (r == VK_SUCCESS && ci && out && !(ci->flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) && ci->pAttachments)
    {
        std::lock_guard<std::mutex> l(lk);
        std::vector<uint64_t> v;
        for (uint32_t i = 0; i < ci->attachmentCount; i++) v.push_back((uint64_t)ci->pAttachments[i]);
        if (fbs.size() < 100000) fbs[(uint64_t)*out] = std::move(v);
    }
    return r;
}
static VKAPI_ATTR void VKAPI_CALL DestroyFramebuffer(VkDevice d, VkFramebuffer f, const VkAllocationCallbacks *a)
{
    { std::lock_guard<std::mutex> l(lk); fbs.erase((uint64_t)f); }
    GetDev(Key(d))->DestroyFramebuffer(d, f, a);
}

// ---- command buffers (recorded only while a probe runs)
static VKAPI_ATTR VkResult VKAPI_CALL BeginCommandBuffer(VkCommandBuffer cb, const VkCommandBufferBeginInfo *bi)
{
    if (On()) { std::lock_guard<std::mutex> l(lk); auto it = cbs.find(cb); if (it != cbs.end()) { it->second.ev.clear(); it->second.cur = -1; } }
    return D(cb)->BeginCommandBuffer(cb, bi);
}
// The first attachment that is an image (not a depth one: in a render pass, attachment 0 is mostly the colour target)
static void RpBegin(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi)
{
    if (!On() || !bi) return;
    std::lock_guard<std::mutex> l(lk);
    int t = -1; uint32_t n = 0;
    const VkRenderPassAttachmentBeginInfo *ab = nullptr;
    for (const VkBaseInStructure *p = (const VkBaseInStructure *)bi->pNext; p; p = p->pNext)
        if (p->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) ab = (const VkRenderPassAttachmentBeginInfo *)p;
    if (ab && ab->attachmentCount) { n = ab->attachmentCount; t = TgtView((uint64_t)ab->pAttachments[0]); }
    else
    {
        auto it = fbs.find((uint64_t)bi->framebuffer);
        if (it != fbs.end() && !it->second.empty()) { n = (uint32_t)it->second.size(); t = TgtView(it->second[0]); }
    }
    cbs[cb].cur = t;
    Push(cb, { 1, n, 0, t });
}
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, VkSubpassContents c)
{ RpBegin(cb, bi); hcv::RpBegin(cb, bi); D(cb)->CmdBeginRenderPass(cb, bi, c); }
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, const VkSubpassBeginInfo *sb)
{ RpBegin(cb, bi); hcv::RpBegin(cb, bi); D(cb)->CmdBeginRenderPass2(cb, bi, sb); }
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderPass2KHR(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi, const VkSubpassBeginInfo *sb)
{ RpBegin(cb, bi); hcv::RpBegin(cb, bi); D(cb)->CmdBeginRenderPass2KHR(cb, bi, sb); }
static void RBegin(VkCommandBuffer cb, const VkRenderingInfo *ri)
{
    if (!On() || !ri) return;
    std::lock_guard<std::mutex> l(lk);
    const int t = (ri->colorAttachmentCount && ri->pColorAttachments) ? TgtView((uint64_t)ri->pColorAttachments[0].imageView) : -1;
    cbs[cb].cur = t;
    Push(cb, { 1, ri->colorAttachmentCount, 0, t });
    if (ri->colorAttachmentCount && ri->pColorAttachments && ri->pColorAttachments[0].loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR)
        Push(cb, { 5, 0, 0, t });
}
static VKAPI_ATTR void VKAPI_CALL CmdBeginRendering(VkCommandBuffer cb, const VkRenderingInfo *ri)
{ RBegin(cb, ri); hcv::RBegin(cb, ri); D(cb)->CmdBeginRendering(cb, ri); }
static VKAPI_ATTR void VKAPI_CALL CmdBeginRenderingKHR(VkCommandBuffer cb, const VkRenderingInfo *ri)
{ RBegin(cb, ri); hcv::RBegin(cb, ri); D(cb)->CmdBeginRenderingKHR(cb, ri); }
static void Draw(VkCommandBuffer cb, uint8_t k, uint32_t a, uint32_t b)
{
    if (!On()) return;
    std::lock_guard<std::mutex> l(lk);
    CbRec &r = cbs[cb];
    if (r.ev.size() < 6000) r.ev.push_back({ k, a, b, r.cur });
}
static VKAPI_ATTR void VKAPI_CALL CmdDraw(VkCommandBuffer cb, uint32_t v, uint32_t n, uint32_t fv, uint32_t fi)
{ Draw(cb, 2, v, n); hcv::Draw(cb, v, false); D(cb)->CmdDraw(cb, v, n, fv, fi); }
static VKAPI_ATTR void VKAPI_CALL CmdDrawIndexed(VkCommandBuffer cb, uint32_t i, uint32_t n, uint32_t fi, int32_t vo, uint32_t fin)
{ Draw(cb, 3, i, n); hcv::Draw(cb, i, true); D(cb)->CmdDrawIndexed(cb, i, n, fi, vo, fin); }
static VKAPI_ATTR void VKAPI_CALL CmdDrawIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t c, uint32_t s)
{ Draw(cb, 4, c, 0); hcv::Draw(cb, 1000, false); D(cb)->CmdDrawIndirect(cb, b, o, c, s); }
static VKAPI_ATTR void VKAPI_CALL CmdDrawIndexedIndirect(VkCommandBuffer cb, VkBuffer b, VkDeviceSize o, uint32_t c, uint32_t s)
{ Draw(cb, 4, c, 0); hcv::Draw(cb, 1000, true); D(cb)->CmdDrawIndexedIndirect(cb, b, o, c, s); }
static void Copy(VkCommandBuffer cb, uint8_t k, VkImage s, VkImage d)
{
    if (!On()) return;
    std::lock_guard<std::mutex> l(lk);
    Push(cb, { k, (uint32_t)Tgt((uint64_t)s), 0, Tgt((uint64_t)d) });
}
static VKAPI_ATTR void VKAPI_CALL CmdCopyImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageCopy *r)
{ Copy(cb, 6, s, d); D(cb)->CmdCopyImage(cb, s, sl, d, dl, n, r); }
static VKAPI_ATTR void VKAPI_CALL CmdCopyImage2(VkCommandBuffer cb, const VkCopyImageInfo2 *ci)
{ if (ci) Copy(cb, 6, ci->srcImage, ci->dstImage); D(cb)->CmdCopyImage2(cb, ci); }
static VKAPI_ATTR void VKAPI_CALL CmdCopyImage2KHR(VkCommandBuffer cb, const VkCopyImageInfo2 *ci)
{ if (ci) Copy(cb, 6, ci->srcImage, ci->dstImage); D(cb)->CmdCopyImage2KHR(cb, ci); }
static VKAPI_ATTR void VKAPI_CALL CmdBlitImage(VkCommandBuffer cb, VkImage s, VkImageLayout sl, VkImage d, VkImageLayout dl, uint32_t n, const VkImageBlit *r, VkFilter f)
{ Copy(cb, 7, s, d); D(cb)->CmdBlitImage(cb, s, sl, d, dl, n, r, f); }
static VKAPI_ATTR void VKAPI_CALL CmdBlitImage2(VkCommandBuffer cb, const VkBlitImageInfo2 *bi)
{ if (bi) Copy(cb, 7, bi->srcImage, bi->dstImage); D(cb)->CmdBlitImage2(cb, bi); }
static VKAPI_ATTR void VKAPI_CALL CmdBlitImage2KHR(VkCommandBuffer cb, const VkBlitImageInfo2 *bi)
{ if (bi) Copy(cb, 7, bi->srcImage, bi->dstImage); D(cb)->CmdBlitImage2KHR(cb, bi); }
static VKAPI_ATTR void VKAPI_CALL CmdClearColorImage(VkCommandBuffer cb, VkImage im, VkImageLayout il, const VkClearColorValue *c, uint32_t n, const VkImageSubresourceRange *r)
{
    if (On()) { std::lock_guard<std::mutex> l(lk); Push(cb, { 5, 0, 0, Tgt((uint64_t)im) }); }
    D(cb)->CmdClearColorImage(cb, im, il, c, n, r);
}
static VKAPI_ATTR void VKAPI_CALL CmdDispatch(VkCommandBuffer cb, uint32_t x, uint32_t y, uint32_t z)
{ Draw(cb, 9, x * y * z, 0); D(cb)->CmdDispatch(cb, x, y, z); }

// ---- submission order
static void Submitted(const VkCommandBuffer *c, uint32_t n)
{
    const int a = armed.load();
    if (!a || !c) return;
    std::lock_guard<std::mutex> l(lk);
    for (uint32_t i = 0; i < n; i++)
    {
        submitted++;
        auto it = cbs.find(c[i]);
        if (it == cbs.end()) continue;
        if (a == 2 && !it->second.ev.empty()) frame.push_back({ submitted, it->second.ev });   // kept: a buffer may be submitted again
    }
}
static void Submit(uint32_t n, const VkSubmitInfo *s) { if (On() && s) for (uint32_t i = 0; i < n; i++) Submitted(s[i].pCommandBuffers, s[i].commandBufferCount); }
static void Submit2(uint32_t n, const VkSubmitInfo2 *s)
{
    if (!On() || !s) return;
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t j = 0; j < s[i].commandBufferInfoCount; j++) Submitted(&s[i].pCommandBufferInfos[j].commandBuffer, 1);
}

static void Name(int t, char *b, size_t n)
{
    if (t >= 100) snprintf(b, n, "BB%d", t - 100);
    else if (t >= 0 && t < (int)table.size())
    {
        auto it = imgs.find(table[t]);
        if (it != imgs.end()) snprintf(b, n, "#%d:%ux%u/%d", t, it->second.w, it->second.h, it->second.fmt);
        else snprintf(b, n, "#%d", t);
    }
    else snprintf(b, n, t == -3 ? "?view" : t == -2 ? "?image" : "none");
}
static bool Full(int t)
{
    if (t >= 100) return true;
    if (t < 0 || t >= (int)table.size()) return false;
    auto it = imgs.find(table[t]);
    // t2: also images at least half the swap chain's width and height -- a game (an emulated one) drawing its picture and
    // HUD at its own resolution (Uncharted: 1920x1080 and the like under a 3840x2160 swap chain)
    return it != imgs.end() && it->second.w * 2 >= bbW && it->second.h * 2 >= bbH && it->second.w <= bbW * 2;
}
static void Dump(double at)
{
    LOGI("BFI Presenter: HUD probe, frame %d of 3 (%.0f s after the press): %d command buffers submitted in the frame, %zu recorded; swap chain %ux%u",
         3 - left.load() + 1, at, submitted, frame.size(), bbW, bbH);
    int shown = 0;
    for (auto &fl : frame)
    {
        bool touches = false;
        for (auto &e : fl.second) if (Full(e.tgt) || ((e.kind == 6 || e.kind == 7) && Full((int)e.a))) { touches = true; break; }
        if (!touches) continue;
        if (++shown > 30) { LOGI("BFI Presenter: HUD probe: (more command buffers left out)"); break; }
        std::string line;
        char b[200], tn[48], sn[48];
        const auto &ev = fl.second;
        size_t i = 0;
        while (i < ev.size())
        {
            const Ev &e = ev[i];
            if (e.kind == 2 || e.kind == 3 || e.kind == 4 || e.kind == 9)
            {
                size_t j = i; uint32_t mn = UINT32_MAX, mx = 0, inst = 0, nd = 0, full3 = 0;
                while (j < ev.size() && (ev[j].kind == 2 || ev[j].kind == 3 || ev[j].kind == 4 || ev[j].kind == 9) && ev[j].tgt == e.tgt)
                {
                    mn = std::min(mn, ev[j].a); mx = std::max(mx, ev[j].a); inst = std::max(inst, ev[j].b); nd++;
                    if (ev[j].kind == 2 && (ev[j].a == 3 || ev[j].a == 4 || ev[j].a == 6) && ev[j].b <= 1) full3++;
                    j++;
                }
                if (!Full(e.tgt) && e.tgt >= 0) { i = j; continue; }
                snprintf(b, sizeof(b), " | %u %s %u-%u x%u%s", nd, e.kind == 3 ? "draws idx" : e.kind == 4 ? "indirect" : e.kind == 9 ? "dispatch" : "draws",
                         mn, mx, inst, full3 ? (std::string(" (") + std::to_string(full3) + " full-screen-like)").c_str() : "");
                line += b; i = j; continue;
            }
            if (e.kind == 1) { Name(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | RT %s%s", tn, e.a > 1 ? (" +" + std::to_string(e.a - 1)).c_str() : ""); }
            else if (e.kind == 5) { Name(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | clear %s", tn); }
            else { Name((int)e.a, sn, sizeof(sn)); Name(e.tgt, tn, sizeof(tn)); snprintf(b, sizeof(b), " | %s %s -> %s", e.kind == 6 ? "copy" : "blit", sn, tn); }
            line += b; i++;
        }
        for (size_t p = 0, part = 0; p < line.size() && part < 12; p += 380, part++)
            LOGI("BFI Presenter: HUD probe: command buffer #%d%s%s", fl.first, part ? " (cont.)" : ":", line.substr(p, 380).c_str());
    }
    if (!shown) LOGI("BFI Presenter: HUD probe: no command buffer touched the swap chain images or an image at least half their size");
}

// At the game's present: its swap chain images (the layer's stand-ins) and size.
static void AtPresent(const VkImage *virt, uint32_t n, VkExtent2D ext)
{
    if (left.load() <= 0) return;
    const double t = Now();
    std::lock_guard<std::mutex> l(lk);
    nbb = std::min<uint32_t>(n, 8);
    for (uint32_t i = 0; i < nbb; i++) bb[i] = (uint64_t)virt[i];
    bbW = ext.width; bbH = ext.height;
    const int a = armed.load();
    if (a == 0)
    {
        if (t < nextT) return;
        for (auto &kv : cbs) { kv.second.ev.clear(); kv.second.cur = -1; }
        frame.clear(); submitted = 0;
        armed = 1;
        return;
    }
    if (a == 1) { frame.clear(); submitted = 0; armed = 2; return; }
    armed = 0;
    Dump(t - t0);
    frame.clear(); table.clear(); submitted = 0;
    for (auto &kv : cbs) { kv.second.ev.clear(); kv.second.cur = -1; }
    nextT = t + 1.0;
    if (--left <= 0) LOGI("BFI Presenter: HUD probe: done");
    done++;
}
static void Start()
{
    t0 = Now(); nextT = 0.0; done = 0;
    left = 3;
    LOGI("BFI Presenter: HUD probe started (settings window): 3 frames, a second apart");
}
static bool Running() { return left.load() > 0; }
static int Done() { return done.load(); }
} // namespace vhp
