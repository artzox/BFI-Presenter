// ============================================================================
// BFI Presenter -- HUD capture for the Vulkan layer (1.0.60 test; HudCapture=1, as the DX add-on's)
//
// Copyright (C) 2026 artzox -- https://github.com/artzox/BFI-Presenter
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Games that draw their HUD over the finished scene in render passes of their own (Uncharted's ports: one pass draws the
// scene's picture into the target with a single full-screen draw, the next draws the HUD into the same target; DriveClub
// the same at 4K): the target is copied just before the first pass after the full-screen one, and again after each pass
// on it that follows (up to four), until the next full-screen pass into it. Copies are only ever made between render
// passes, on the game's own command buffers. Where the two differ is the HUD: the game's motion pass (gvk, gameflow.comp)
// marks it (w = -1), and frame warp neither moves it nor takes a moved pixel from it (bfi_shade.glsl), as the DX HUD mask.
//
// Copying needs the target to allow it: the game's colour targets are made with TRANSFER_SRC added (bfi_hudprobe_vk.h,
// CreateImage) while HudCapture is on when the game starts.
// ============================================================================
#pragma once

namespace hcv
{
#ifdef _WIN64
static std::mutex lk;
static int  want = -1;                              // the targets made copyable (-1 not decided yet: at the first image)
struct ImgInfo { uint32_t w, h; VkFormat fmt; VkImageUsageFlags use; };
struct ViewInfo { VkImage img; uint32_t mip, layer; };
struct RpInfo { int att = -1; VkImageLayout init = VK_IMAGE_LAYOUT_UNDEFINED, fin = VK_IMAGE_LAYOUT_UNDEFINED; VkAttachmentLoadOp load = VK_ATTACHMENT_LOAD_OP_LOAD; };
static std::unordered_map<uint64_t, ImgInfo> imgs;
static std::unordered_map<uint64_t, ViewInfo> views;
static std::unordered_map<uint64_t, RpInfo> rps;
// a command buffer's render pass under way, and the one before it
struct CbState
{
    VkImage tgt = VK_NULL_HANDLE; ViewInfo sub = {}; VkImageLayout endL = VK_IMAGE_LAYOUT_UNDEFINED; bool in = false, dyn = false;
    uint32_t draws = 0, first = 0, most = 0; bool firstIdx = false;
    VkImage prevTgt = VK_NULL_HANDLE; bool prevFull = false;
};
static std::unordered_map<VkCommandBuffer, CbState> cbs;
// t11: the command buffer this thread last began a followed pass on, and its state (elements of an unordered_map keep their
// address; none is ever erased) -- draws are counted without the lock (a command buffer is recorded by one thread at a
// time; id Tech records on many threads at once, thousands of draws a frame, and the lock on each slowed it down)
static thread_local VkCommandBuffer tlCb = VK_NULL_HANDLE;
static thread_local CbState *tlSt = nullptr;
// the copies, one pair per size and format of target (the last pair used in a frame is the one read)
struct Pair { uint32_t w = 0, h = 0; VkFormat fmt = VK_FORMAT_UNDEFINED; gvk::Img a, b; double used = 0.0; };
static const int kPairs = 3;
static Pair pairs[kPairs];
static int cur = -1;                                 // the pair of the target being followed
static VkImage capTgt = VK_NULL_HANDLE; static bool open = false; static int afters = 0;
static int lastPair = -1; static bool fresh = false; // this frame: the pair with a copy before and after the HUD
static uint32_t scrW = 0, scrH = 0;
static uint32_t secFrames = 0, secBefore = 0, secAfter = 0, secUsed = 0, secNoSrc = 0, secUi = 0, secUiUsed = 0;
static double capT = -10.0;                          // t8: when the HUD was last found by the two copies
// t8: a HUD layer of the game's own (Indiana Jones and the Great Circle: the HUD drawn as quads into a transparent target the
// size of the screen, blended over the finished picture at the end) -- a target that gets only small draws in a frame and
// is never drawn whole: copied once after its last pass on a command buffer (when the next pass there begins), and where
// it has colour or alpha is HUD. Used where the two copies above found nothing.
struct TgtFrame { uint32_t draws = 0, most = 0; bool full = false; };
static std::unordered_map<uint64_t, TgtFrame> tf;   // this frame, by target
struct UiPend { bool on = false; VkCommandBuffer cb = VK_NULL_HANDLE; VkImage img = VK_NULL_HANDLE; ViewInfo sub = {}; VkImageLayout L = VK_IMAGE_LAYOUT_UNDEFINED; ImgInfo ii = {}; };
static UiPend uiPend;
static Pair uiPairs[2];
static int uiLast = -1; static bool uiFresh = false; static double uiT = -10.0; static uint64_t uiArea = 0;
static bool loggedUi = false;
// t91: how often each of the two is there, over the last presents, and which one the HUD comes from. The two copies went first wherever they were
// made at all: Indiana Jones got a pair from some other target in every fourth frame (both black in the capture), used for 0.1 s each, and its
// HUD layer, there in every frame, was never used again.
static double ratePair = 0.0, rateUi = 0.0; static bool useUi = false, gaveUi = false;
static void Judge(bool pair, bool ui)
{
    ratePair += 0.05 * ((pair ? 1.0 : 0.0) - ratePair); rateUi += 0.05 * ((ui ? 1.0 : 0.0) - rateUi);
    const bool was = useUi;
    if (!useUi && rateUi > 0.3 && rateUi > 1.5 * ratePair) useUi = true;
    else if (useUi && (rateUi < 0.1 || ratePair > 1.2 * rateUi)) useUi = false;
    static int n = 0;
    if (useUi != was && ratePair > 0.02 && n++ < 10)
        LOGI("BFI Presenter: HUD capture: the HUD is taken from %s (the game's own layer is there in %.0f%% of the presents, a frame before and after it in %.0f%%)",
             useUi ? "the game's own HUD layer" : "the frame before and after it", 100.0 * rateUi, 100.0 * ratePair);
}
static double logT = 0.0; static int logs = 0;
static bool loggedMade = false, loggedSrc = false;

static bool Want()
{
    if (want < 0)
    {
        // t4: at every start (HudCaptureTargets=1, the default), so the capture can be turned on in the settings window
        // while the game runs -- its targets' use is fixed when they are made, and the game remakes them only on a
        // resolution change. HudCaptureTargets=0 leaves them as the game makes them unless HudCapture is on at the start.
        want = (g_shared.hudCapTargets || hauto::Cap(g_shared)) ? 1 : 0;
        if (want) LOGI("BFI Presenter: HUD capture: the game's colour targets are made so they can be copied (HudCapture %s)",
                       g_shared.hudAuto ? "Automatic" : g_shared.hudCapture ? "on" : "off for now: it can be turned on in the settings window");
    }
    return want == 1;
}
static bool On() { return Want() && hauto::Cap(g_shared) && afill::Fills(g_shared) && g_shared.warpGame; }
// Where the HUD comes from now (the settings window): 1 the frame before and after it, 2 its own layer, 0 neither
static int HowNow() { std::lock_guard<std::mutex> l(lk); const double t = Now(); return t - capT < 1.0 ? 1 : t - uiT < 1.0 ? 2 : 0; }

static void OnImage(VkImage im, const VkImageCreateInfo *ci)
{
    if (!Want() || ci->imageType != VK_IMAGE_TYPE_2D || !(ci->usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return;
    std::lock_guard<std::mutex> l(lk);
    if (imgs.size() < 100000) imgs[(uint64_t)im] = { ci->extent.width, ci->extent.height, ci->format, ci->usage };
}
static void OnView(VkImageView v, const VkImageViewCreateInfo *ci)
{
    if (!Want()) return;
    std::lock_guard<std::mutex> l(lk);
    if (!imgs.count((uint64_t)ci->image)) return;
    if (views.size() < 200000) views[(uint64_t)v] = { ci->image, ci->subresourceRange.baseMipLevel, ci->subresourceRange.baseArrayLayer };
}
// The colour attachment the first subpass draws into, and its layouts.
template <class A, class S> static RpInfo RpOf(uint32_t na, const A *att, uint32_t ns, const S *sub)
{
    RpInfo r;
    if (!ns || !sub || !sub[0].colorAttachmentCount || !sub[0].pColorAttachments) return r;
    const uint32_t i = sub[0].pColorAttachments[0].attachment;
    if (i == VK_ATTACHMENT_UNUSED || i >= na || !att) return r;
    r.att = (int)i; r.init = att[i].initialLayout; r.fin = att[i].finalLayout; r.load = att[i].loadOp;
    if (ns > 1) r.att = -1;                           // several subpasses: left alone
    return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{
    const VkResult r = GetDev(Key(d))->CreateRenderPass(d, ci, a, out);
    if (r == VK_SUCCESS && ci && out && Want())
    { std::lock_guard<std::mutex> l(lk); if (rps.size() < 50000) rps[(uint64_t)*out] = RpOf(ci->attachmentCount, ci->pAttachments, ci->subpassCount, ci->pSubpasses); }
    return r;
}
static void Rp2(VkRenderPass rp, const VkRenderPassCreateInfo2 *ci)
{
    if (!ci || !Want()) return;
    std::lock_guard<std::mutex> l(lk);
    if (rps.size() < 50000) rps[(uint64_t)rp] = RpOf(ci->attachmentCount, ci->pAttachments, ci->subpassCount, ci->pSubpasses);
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice d, const VkRenderPassCreateInfo2 *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{ const VkResult r = GetDev(Key(d))->CreateRenderPass2(d, ci, a, out); if (r == VK_SUCCESS && out) Rp2(*out, ci); return r; }
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2KHR(VkDevice d, const VkRenderPassCreateInfo2 *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{ const VkResult r = GetDev(Key(d))->CreateRenderPass2KHR(d, ci, a, out); if (r == VK_SUCCESS && out) Rp2(*out, ci); return r; }

// A target worth following: a colour target at least half the swap chain's size each way (a game drawing at its own
// resolution under a larger swap chain), not larger than twice it.
// t6: a picture -- three or four channels (DriveClub also draws one full-screen pass, then more, into one- and two-channel
// targets of its render size: copied as well, they took the place of its HUD target in some frames)
static bool Picture(VkFormat f)
{
    const int v = (int)f;
    if ((v >= 9 && v <= 22) || (v >= 70 && v <= 83) || (v >= 98 && v <= 103)) return false;   // R8, RG8, R16, RG16, R32, RG32
    return (v >= 23 && v <= 109) || v == 122;         // 8-bit to 32-bit colour formats (packed 10-bit and 11-11-10 float included)
}
static uint64_t bestArea = 0; static double bestT = 0.0;   // t6: the largest target the HUD was found in lately
static uint64_t frameArea = 0;                             // and in this frame so far
static bool Eligible(const ImgInfo &ii)
{
    if (!scrW || !scrH || !Picture(ii.fmt)) return false;
    if (!(ii.w * 2 >= scrW && ii.h * 2 >= scrH && ii.w <= scrW * 2 && ii.h <= scrH * 2)) return false;
    // smaller than the target the HUD was found in lately: not followed (fewer copies, and never in its place)
    if ((uint64_t)ii.w * ii.h < bestArea && Now() - bestT < 2.0) return false;
    return true;
}
static int PairFor(DeviceData *d, const ImgInfo &ii)
{
    const double t = Now();
    for (int i = 0; i < kPairs; i++) if (pairs[i].a.img && pairs[i].w == ii.w && pairs[i].h == ii.h && pairs[i].fmt == ii.fmt) { pairs[i].used = t; return i; }
    // a free pair, else one unused for 5 s (its old images left for good: a command buffer may still name them)
    int k = -1;
    for (int i = 0; i < kPairs && k < 0; i++) if (!pairs[i].a.img) k = i;
    for (int i = 0; i < kPairs && k < 0; i++) if (t - pairs[i].used > 5.0) k = i;
    if (k < 0) return -1;
    Pair p; p.w = ii.w; p.h = ii.h; p.fmt = ii.fmt; p.used = t;
    if (!gvk::MakeImg(d, p.a, ii.fmt, ii.w, ii.h) || !gvk::MakeImg(d, p.b, ii.fmt, ii.w, ii.h))
    {
        gvk::FreeImg(d, p.a);
        static int failed = 0;
        if (failed++ < 2) LOGW("BFI Presenter: HUD capture: its copies (%ux%u, format %d) could not be made", ii.w, ii.h, (int)ii.fmt);
        return -1;
    }
    pairs[k] = p;                                    // (an old pair's images are not freed: rarely, and never in use by us)
    if (!loggedMade) { loggedMade = true; LOGI("BFI Presenter: HUD capture: copies made (%ux%u, format %d)", ii.w, ii.h, (int)ii.fmt); }
    return k;
}
// The target copied into dst (outside a render pass), from layout L and back to it.
static void CopyInto(DeviceData *d, VkCommandBuffer cb, VkImage src, const ViewInfo &sub, VkImageLayout L, gvk::Img &dst)
{
    VkImageMemoryBarrier b[2] = {};
    b[0] = ImgBarrier(src, L, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
    b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, sub.mip, 1, sub.layer, 1 };
    b[1] = ImgBarrier(dst.img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
    VkImageCopy ic = {};
    ic.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, sub.mip, sub.layer, 1 };
    ic.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    ic.extent = { dst.w, dst.h, 1 };
    d->CmdCopyImage(cb, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &ic);
    b[0] = ImgBarrier(src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, L, VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT);
    b[0].subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, sub.mip, 1, sub.layer, 1 };
    b[1] = ImgBarrier(dst.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
    d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 2, b);
}

static int UiFor(DeviceData *d, const ImgInfo &ii)
{
    for (int i = 0; i < 2; i++) if (uiPairs[i].a.img && uiPairs[i].w == ii.w && uiPairs[i].h == ii.h && uiPairs[i].fmt == ii.fmt) { uiPairs[i].used = Now(); return i; }
    int k = -1;
    for (int i = 0; i < 2 && k < 0; i++) if (!uiPairs[i].a.img) k = i;
    for (int i = 0; i < 2 && k < 0; i++) if (Now() - uiPairs[i].used > 5.0) k = i;
    if (k < 0) return -1;
    Pair p; p.w = ii.w; p.h = ii.h; p.fmt = ii.fmt; p.used = Now();
    if (!gvk::MakeImg(d, p.a, ii.fmt, ii.w, ii.h)) return -1;
    uiPairs[k] = p;
    return k;
}
// The HUD layer waiting on cb copied, unless the pass beginning there is on it again (under lk).
static void UiFlush(VkCommandBuffer cb, VkImage next)
{
    if (!uiPend.on || uiPend.cb != cb || uiPend.img == next) return;
    uiPend.on = false;
    auto t = tf.find((uint64_t)uiPend.img);
    if (t == tf.end() || t->second.full || t->second.draws < 3 || !(uiPend.ii.use & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return;
    const uint64_t area = (uint64_t)uiPend.ii.w * uiPend.ii.h;
    if (uiFresh && area < uiArea) return;            // a larger one this frame already
    DeviceData *d = vhp::D(cb);
    if (!d || !d->CmdCopyImage) return;
    const int k = UiFor(d, uiPend.ii);
    if (k < 0) return;
    CopyInto(d, cb, uiPend.img, uiPend.sub, uiPend.L, uiPairs[k].a);
    uiLast = k; uiFresh = true; uiArea = area; uiT = Now();
    secUi++;
    if (!loggedUi) { loggedUi = true; LOGI("BFI Presenter: HUD capture: the game's own HUD layer found (%ux%u, format %d) -- copied after its last pass", uiPend.ii.w, uiPend.ii.h, (int)uiPend.ii.fmt); }
}

// A render pass begins on cb with view v as its colour target, in layout L (its contents kept: load).
static void Begin(VkCommandBuffer cb, uint64_t v, VkImageLayout L, VkImageLayout endL, bool keep, bool dyn)
{
    std::lock_guard<std::mutex> l(lk);
    CbState &st = cbs[cb];
    st.in = false; st.tgt = VK_NULL_HANDLE;
    auto vi = views.find(v);
    UiFlush(cb, vi == views.end() ? VK_NULL_HANDLE : vi->second.img);
    if (vi == views.end()) return;
    auto ii = imgs.find((uint64_t)vi->second.img);
    if (ii == imgs.end() || !Eligible(ii->second)) return;
    tlCb = cb; tlSt = &st;
    st.in = true; st.dyn = dyn; st.tgt = vi->second.img; st.sub = vi->second; st.endL = endL; st.draws = 0; st.first = 0; st.most = 0; st.firstIdx = false;
    // the pass right before this one on this command buffer drew the whole target once: the frame before its HUD
    if (!(st.prevFull && st.prevTgt == st.tgt && keep && L != VK_IMAGE_LAYOUT_UNDEFINED)) return;
    if (!(ii->second.use & VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
    {
        secNoSrc++;
        if (!loggedSrc) { loggedSrc = true; LOGW("BFI Presenter: HUD capture: the game's target can't be copied (made while HudCapture was off, with HudCaptureTargets=0) -- restart the game"); }
        return;
    }
    DeviceData *d = vhp::D(cb);
    if (!d || !d->CmdCopyImage) return;
    const int k = PairFor(d, ii->second);
    if (k < 0 || (fresh && lastPair == k)) return;   // (the HUD already found this frame: a later pass like it left alone)
    CopyInto(d, cb, st.tgt, st.sub, L, pairs[k].b);
    cur = k; capTgt = st.tgt; open = true; afters = 0;
    secBefore++;
}
static void RpBegin(VkCommandBuffer cb, const VkRenderPassBeginInfo *bi)
{
    if (!On() || !bi) return;
    RpInfo rp;
    uint64_t v = 0;
    {
        std::lock_guard<std::mutex> l(lk);
        auto it = rps.find((uint64_t)bi->renderPass);
        if (it == rps.end() || it->second.att < 0) { UiFlush(cb, VK_NULL_HANDLE); cbs[cb].in = false; cbs[cb].prevFull = false; return; }
        rp = it->second;
        const VkRenderPassAttachmentBeginInfo *ab = nullptr;
        for (const VkBaseInStructure *p = (const VkBaseInStructure *)bi->pNext; p; p = p->pNext)
            if (p->sType == VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO) ab = (const VkRenderPassAttachmentBeginInfo *)p;
        if (ab && (uint32_t)rp.att < ab->attachmentCount) v = (uint64_t)ab->pAttachments[rp.att];
        else
        {
            std::lock_guard<std::mutex> l2(vhp::lk);         // vhp's map of framebuffers (it never takes ours under its own)
            auto f = vhp::fbs.find((uint64_t)bi->framebuffer);
            if (f != vhp::fbs.end() && (size_t)rp.att < f->second.size()) v = f->second[rp.att];
        }
    }
    Begin(cb, v, rp.init, rp.fin, rp.load == VK_ATTACHMENT_LOAD_OP_LOAD, false);
}
static void RBegin(VkCommandBuffer cb, const VkRenderingInfo *ri)
{
    if (!On() || !ri) return;
    if ((ri->flags & VK_RENDERING_RESUMING_BIT) || !ri->colorAttachmentCount || !ri->pColorAttachments)
    { std::lock_guard<std::mutex> l(lk); if (!(ri->flags & VK_RENDERING_RESUMING_BIT)) UiFlush(cb, VK_NULL_HANDLE); cbs[cb].prevFull = false; return; }
    const VkRenderingAttachmentInfo &a = ri->pColorAttachments[0];
    Begin(cb, (uint64_t)a.imageView, a.imageLayout, a.imageLayout, a.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD, true);
}
static void Draw(VkCommandBuffer cb, uint32_t n, bool indexed)
{
    if (cb != tlCb || !tlSt || !tlSt->in) return;     // not a followed pass recorded on this thread: nothing to count
    CbState &st = *tlSt;
    if (st.draws++ == 0) { st.first = n; st.firstIdx = indexed; }
    st.most = std::max(st.most, n);
}
// The render pass on cb has ended (after the game's call).
static void End(VkCommandBuffer cb)
{
    if (!On()) return;
    std::lock_guard<std::mutex> l(lk);
    auto it = cbs.find(cb);
    if (it == cbs.end()) return;
    CbState &st = it->second;
    if (!st.in) { st.prevFull = false; st.prevTgt = VK_NULL_HANDLE; return; }
    st.in = false;
    // one draw of a full-screen triangle or quad: the whole target drawn anew (a pass of HUD quads has more than one)
    const bool full = st.draws == 1 && st.first <= 4;
    if (open && st.tgt == capTgt && cur >= 0)
    {
        if (full) open = false;                       // the target drawn anew: the HUD is done with it
        // HUD-like: small draws only (quads and short strips; the scene's passes draw meshes of many thousand indices)
        else if (st.draws > 0 && st.most <= 4000 && afters < 4 && st.endL != VK_IMAGE_LAYOUT_UNDEFINED)
        {
            DeviceData *d = vhp::D(cb);
            if (d && d->CmdCopyImage)
            {
                CopyInto(d, cb, st.tgt, st.sub, st.endL, pairs[cur].a);
                afters++; secAfter++;
                // t6: the largest target with the HUD wins this frame (a smaller one after it is left alone)
                const uint64_t area = (uint64_t)pairs[cur].w * pairs[cur].h;
                if (!fresh || area >= frameArea) { lastPair = cur; fresh = true; frameArea = area; capT = Now(); }
                if (area >= bestArea || Now() - bestT >= 2.0) { bestArea = area; bestT = Now(); }
            }
        }
    }
    // t8: the HUD layer -- this target's passes this frame, and the last one waiting to be copied
    {
        TgtFrame &t = tf[(uint64_t)st.tgt];
        t.draws += st.draws; t.most = std::max(t.most, st.most);
        if (full || st.most > 300) t.full = true;     // drawn whole, or more than quads and text: not a HUD layer
        if (!t.full && st.draws > 0 && st.endL != VK_IMAGE_LAYOUT_UNDEFINED && st.tgt != capTgt)
        {
            auto ii = imgs.find((uint64_t)st.tgt);
            if (ii != imgs.end()) { uiPend.on = true; uiPend.cb = cb; uiPend.img = st.tgt; uiPend.sub = st.sub; uiPend.L = st.endL; uiPend.ii = ii->second; }
        }
    }
    st.prevFull = full; st.prevTgt = st.tgt;
}
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRenderPass(cb); End(cb); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass2(VkCommandBuffer cb, const VkSubpassEndInfo *e) { vhp::D(cb)->CmdEndRenderPass2(cb, e); End(cb); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass2KHR(VkCommandBuffer cb, const VkSubpassEndInfo *e) { vhp::D(cb)->CmdEndRenderPass2KHR(cb, e); End(cb); }
// dynamic rendering: a suspended pass (continued in the next command buffer) is ended there
static VKAPI_ATTR void VKAPI_CALL CmdEndRendering(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRendering(cb); End(cb); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderingKHR(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRenderingKHR(cb); End(cb); }

// For the game's motion pass at its present (gvk::AtPresent, before AtPresent below): this frame's copies after and
// before its HUD, if both were made.
// t8: or the game's HUD layer (*layer = true: one copy, its colour and alpha are the HUD). A present with neither of this
// frame's (frame generation: the generated frames' presents) uses the last within 0.1 s -- the HUD rarely moves.
static bool Views(VkImageView *after, VkImageView *before, bool *layer)
{
    if (!On()) return false;
    std::lock_guard<std::mutex> l(lk);
    const double t = Now();
    *layer = false; gaveUi = false;
    const bool uiOk = (uiFresh || t - uiT < 0.1) && uiLast >= 0 && uiPairs[uiLast].a.view;
    if (!(useUi && uiOk) && (fresh || t - capT < 0.1) && lastPair >= 0 && pairs[lastPair].a.view && pairs[lastPair].b.view)
    {
        *after = pairs[lastPair].a.view; *before = pairs[lastPair].b.view;
        secUsed++;
        return true;
    }
    if (uiOk)
    {
        *after = *before = uiPairs[uiLast].a.view; *layer = true; gaveUi = true;
        secUiUsed++;
        return true;
    }
    return false;
}
// The images of those two copies (the frame capture), when Views gave them
static bool Imgs(const gvk::Img **after, const gvk::Img **before)
{
    std::lock_guard<std::mutex> l(lk);
    if (gaveUi && uiLast >= 0 && uiPairs[uiLast].a.img) { *after = *before = &uiPairs[uiLast].a; return true; }   // (the layer itself, twice)
    if (lastPair < 0 || !pairs[lastPair].a.img || !pairs[lastPair].b.img) return false;
    *after = &pairs[lastPair].a; *before = &pairs[lastPair].b;
    return true;
}
// At the game's present: a new frame; once in 10 s, how often the HUD was found.
static void AtPresent(VkExtent2D ext)
{
    if (!Want()) return;
    std::lock_guard<std::mutex> l(lk);
    scrW = ext.width; scrH = ext.height;
    if (On()) Judge(fresh, uiFresh);
    fresh = false; open = false; frameArea = 0;
    uiFresh = false; uiArea = 0; uiPend.on = false; tf.clear();
    if (!hauto::Cap(g_shared) || !afill::Fills(g_shared)) return;
    if (g_shared.hudAuto && secBefore + secUi > 0) hauto::tried = true;   // (watched: common/bfi_hudauto.h)
    secFrames++;
    const double t = Now();
    if (logT == 0.0) logT = t;
    if (t - logT >= 10.0)
    {
        if (logs < 30)
        {
            logs++;
            LOGI("BFI Presenter: HUD capture: last %.0f s: %u frames, %u copies of the frame before its HUD, %u after it, %u presents held with them; "
                 "%u copies of the game's HUD layer, %u presents held with it%s",
                 t - logT, secFrames, secBefore, secAfter, secUsed, secUi, secUiUsed, secNoSrc ? " (the target can't be copied: restart the game)" : "");
        }
        secFrames = secBefore = secAfter = secUsed = secNoSrc = secUi = secUiUsed = 0; logT = t;
    }
}
#else
// 32-bit: no game motion (gvk), so nothing to hold the HUD with -- the entry points pass straight through
static bool Want() { return false; }
static void OnImage(VkImage, const VkImageCreateInfo *) {}
static void OnView(VkImageView, const VkImageViewCreateInfo *) {}
static void RpBegin(VkCommandBuffer, const VkRenderPassBeginInfo *) {}
static void RBegin(VkCommandBuffer, const VkRenderingInfo *) {}
static void Draw(VkCommandBuffer, uint32_t, bool) {}
static bool Views(VkImageView *, VkImageView *, bool *) { return false; }
static bool Imgs(const gvk::Img **, const gvk::Img **) { return false; }
static void AtPresent(VkExtent2D) {}
static int HowNow() { return 0; }
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass(VkDevice d, const VkRenderPassCreateInfo *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{ return GetDev(Key(d))->CreateRenderPass(d, ci, a, out); }
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2(VkDevice d, const VkRenderPassCreateInfo2 *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{ return GetDev(Key(d))->CreateRenderPass2(d, ci, a, out); }
static VKAPI_ATTR VkResult VKAPI_CALL CreateRenderPass2KHR(VkDevice d, const VkRenderPassCreateInfo2 *ci, const VkAllocationCallbacks *a, VkRenderPass *out)
{ return GetDev(Key(d))->CreateRenderPass2KHR(d, ci, a, out); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRenderPass(cb); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass2(VkCommandBuffer cb, const VkSubpassEndInfo *e) { vhp::D(cb)->CmdEndRenderPass2(cb, e); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderPass2KHR(VkCommandBuffer cb, const VkSubpassEndInfo *e) { vhp::D(cb)->CmdEndRenderPass2KHR(cb, e); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRendering(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRendering(cb); }
static VKAPI_ATTR void VKAPI_CALL CmdEndRenderingKHR(VkCommandBuffer cb) { vhp::D(cb)->CmdEndRenderingKHR(cb); }
#endif
} // namespace hcv
