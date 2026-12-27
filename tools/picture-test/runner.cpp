// Runs shader passes (SPIR-V) offscreen on any Vulkan driver (Mesa's lavapipe needs no GPU). Reads a job list:
//   pass <file.spv> <entry> <frag|comp> <w> <h>        w, h = the size drawn (or dispatched in 8x8 groups)
//   ubo <binding> <file>            push <file>
//   tex <set> <binding> <file> <w> <h>                 32-bit float RGBA
//   samp <set> <binding>            sampler alone (HLSL): linear, clamped
//   csamp <set> <binding> <file> <w> <h> <near|lin>    texture with its sampler (GLSL)
//   out <binding> <file> [rgba32f|rgba16f|rgba8|r32f]  frag: colour target <binding>; comp: storage image in set 0
//   run
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>
#define F(X) X(CreateImage) X(DestroyImage) X(GetImageMemoryRequirements) X(BindImageMemory) X(AllocateMemory) X(FreeMemory) \
  X(CreateImageView) X(DestroyImageView) X(CreateSampler) X(CreateDescriptorSetLayout) X(CreateDescriptorPool) X(DestroyDescriptorPool) \
  X(AllocateDescriptorSets) X(UpdateDescriptorSets) X(CreatePipelineLayout) X(CreateShaderModule) X(CreateComputePipelines) \
  X(CreateGraphicsPipelines) X(CreateRenderPass) X(CreateFramebuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdDraw) X(CmdDispatch) \
  X(CmdBindPipeline) X(CmdBindDescriptorSets) X(CmdPushConstants) X(CmdPipelineBarrier) X(CreateBuffer) X(DestroyBuffer) \
  X(GetBufferMemoryRequirements) X(BindBufferMemory) X(MapMemory) X(CmdCopyBufferToImage) X(CmdCopyImageToBuffer) X(CreateCommandPool) \
  X(AllocateCommandBuffers) X(BeginCommandBuffer) X(EndCommandBuffer) X(QueueSubmit) X(QueueWaitIdle) X(GetDeviceQueue)
#define X(n) static PFN_vk##n n;
F(X)
#undef X
#define OK(x) do { VkResult r_ = (x); if (r_) { fprintf(stderr, "%s = %d (line %d)\n", #x, r_, __LINE__); exit(1); } } while (0)
static VkDevice dev; static VkPhysicalDeviceMemoryProperties mp; static VkQueue q; static VkCommandBuffer cb;
static uint32_t Mem(uint32_t bits, VkMemoryPropertyFlags f) { for (uint32_t i = 0; i < mp.memoryTypeCount; i++) if ((bits >> i & 1) && (mp.memoryTypes[i].propertyFlags & f) == f) return i; exit(2); }
static std::vector<char> Read(const std::string &p) { std::ifstream f(p, std::ios::binary); if (!f) { fprintf(stderr, "no %s\n", p.c_str()); exit(1); } return { std::istreambuf_iterator<char>(f), {} }; }
struct Buf { VkBuffer b; VkDeviceMemory m; char *p; };
static Buf MakeBuf(size_t n, VkBufferUsageFlags u)
{
    Buf r; VkBufferCreateInfo ci{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO }; ci.size = n; ci.usage = u; OK(CreateBuffer(dev, &ci, 0, &r.b));
    VkMemoryRequirements mr; GetBufferMemoryRequirements(dev, r.b, &mr);
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = mr.size; ai.memoryTypeIndex = Mem(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    OK(AllocateMemory(dev, &ai, 0, &r.m)); OK(BindBufferMemory(dev, r.b, r.m, 0)); OK(MapMemory(dev, r.m, 0, VK_WHOLE_SIZE, 0, (void **)&r.p)); return r;
}
struct Img { VkImage i; VkDeviceMemory m; VkImageView v; uint32_t w, h; VkFormat f; };
static Img MakeImg(uint32_t w, uint32_t h, VkFormat f, VkImageUsageFlags u)
{
    Img r{}; r.w = w; r.h = h; r.f = f;
    VkImageCreateInfo ci{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO }; ci.imageType = VK_IMAGE_TYPE_2D; ci.format = f; ci.extent = { w, h, 1 }; ci.mipLevels = ci.arrayLayers = 1; ci.samples = VK_SAMPLE_COUNT_1_BIT; ci.usage = u;
    OK(CreateImage(dev, &ci, 0, &r.i)); VkMemoryRequirements mr; GetImageMemoryRequirements(dev, r.i, &mr);
    VkMemoryAllocateInfo ai{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO }; ai.allocationSize = mr.size; ai.memoryTypeIndex = Mem(mr.memoryTypeBits, 0);
    OK(AllocateMemory(dev, &ai, 0, &r.m)); OK(BindImageMemory(dev, r.i, r.m, 0));
    VkImageViewCreateInfo vi{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO }; vi.image = r.i; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = f; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    OK(CreateImageView(dev, &vi, 0, &r.v)); return r;
}
static void Begin() { VkCommandBufferBeginInfo b{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO }; OK(BeginCommandBuffer(cb, &b)); }
static void End() { OK(EndCommandBuffer(cb)); VkSubmitInfo s{ VK_STRUCTURE_TYPE_SUBMIT_INFO }; s.commandBufferCount = 1; s.pCommandBuffers = &cb; OK(QueueSubmit(q, 1, &s, 0)); OK(QueueWaitIdle(q)); }
static void Bar(VkImage i, VkImageLayout a, VkImageLayout b)
{
    VkImageMemoryBarrier m{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER }; m.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; m.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    m.oldLayout = a; m.newLayout = b; m.srcQueueFamilyIndex = m.dstQueueFamilyIndex = ~0u; m.image = i; m.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, 0, 0, 0, 1, &m);
}
static const VkImageLayout GEN = VK_IMAGE_LAYOUT_GENERAL;
static std::map<std::string, Img> texs;     // inputs kept by name: a job uses the same frames in many passes
static Img &Tex(const std::string &p, uint32_t w, uint32_t h)
{
    auto it = texs.find(p); if (it != texs.end()) return it->second;
    auto d = Read(p); if (d.size() != (size_t)w * h * 16) { fprintf(stderr, "%s: %zu bytes, not %ux%u\n", p.c_str(), d.size(), w, h); exit(1); }
    Buf b = MakeBuf(d.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT); memcpy(b.p, d.data(), d.size());
    Img i = MakeImg(w, h, VK_FORMAT_R32G32B32A32_SFLOAT, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    Begin(); Bar(i.i, VK_IMAGE_LAYOUT_UNDEFINED, GEN); VkBufferImageCopy c{}; c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; c.imageExtent = { w, h, 1 };
    CmdCopyBufferToImage(cb, b.b, i.i, GEN, 1, &c); Bar(i.i, GEN, GEN); End(); DestroyBuffer(dev, b.b, 0); FreeMemory(dev, b.m, 0);
    return texs[p] = i;
}
struct Bind { uint32_t set, b; VkDescriptorType t; Img *i; VkSampler s; VkBuffer u; };
struct Out { uint32_t b; std::string file; VkFormat f; size_t bpp; };
static std::map<std::string, VkShaderModule> mods;
static VkShaderModule Mod(const std::string &p)
{
    auto &m = mods[p]; if (m) return m; auto d = Read(p); VkShaderModuleCreateInfo ci{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO }; ci.codeSize = d.size(); ci.pCode = (const uint32_t *)d.data();
    OK(CreateShaderModule(dev, &ci, 0, &m)); return m;
}
int main(int argc, char **argv)
{
    void *lib = dlopen("libvulkan.so.1", RTLD_NOW); if (!lib) { fprintf(stderr, "no libvulkan\n"); return 1; }
    auto gi = (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr"); VkInstance inst;
    VkApplicationInfo app{ VK_STRUCTURE_TYPE_APPLICATION_INFO }; app.apiVersion = VK_API_VERSION_1_1; VkInstanceCreateInfo ii{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO }; ii.pApplicationInfo = &app;
    OK(((PFN_vkCreateInstance)gi(0, "vkCreateInstance"))(&ii, 0, &inst)); uint32_t n = 1; VkPhysicalDevice ph;
    ((PFN_vkEnumeratePhysicalDevices)gi(inst, "vkEnumeratePhysicalDevices"))(inst, &n, &ph); ((PFN_vkGetPhysicalDeviceMemoryProperties)gi(inst, "vkGetPhysicalDeviceMemoryProperties"))(ph, &mp);
    float pr = 1; VkDeviceQueueCreateInfo qi{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO }; qi.queueCount = 1; qi.pQueuePriorities = &pr;
    VkPhysicalDeviceFeatures fe{}; ((PFN_vkGetPhysicalDeviceFeatures)gi(inst, "vkGetPhysicalDeviceFeatures"))(ph, &fe);
    VkDeviceCreateInfo di{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO }; di.queueCreateInfoCount = 1; di.pQueueCreateInfos = &qi; di.pEnabledFeatures = &fe;
    OK(((PFN_vkCreateDevice)gi(inst, "vkCreateDevice"))(ph, &di, 0, &dev)); auto gd = (PFN_vkGetDeviceProcAddr)gi(inst, "vkGetDeviceProcAddr");
#define X(n) n = (PFN_vk##n)gd(dev, "vk" #n); if (!n) return 1;
    F(X)
#undef X
    GetDeviceQueue(dev, 0, 0, &q); VkCommandPoolCreateInfo pi{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO }; pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; VkCommandPool pool; OK(CreateCommandPool(dev, &pi, 0, &pool));
    VkCommandBufferAllocateInfo ca{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO }; ca.commandPool = pool; ca.commandBufferCount = 1; OK(AllocateCommandBuffers(dev, &ca, &cb));
    VkSampler smp[2]; for (int k = 0; k < 2; k++) { VkSamplerCreateInfo s{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; s.magFilter = s.minFilter = k ? VK_FILTER_LINEAR : VK_FILTER_NEAREST; s.addressModeU = s.addressModeV = s.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; OK(CreateSampler(dev, &s, 0, &smp[k])); }
    std::ifstream job(argv[1]); std::string line, spv, entry, stage; uint32_t w = 0, h = 0; std::vector<Bind> bs; std::vector<Out> outs; std::vector<char> push; const std::string vsF = argc > 2 ? argv[2] : "";
    while (std::getline(job, line))
    {
        std::istringstream s(line); std::string op; s >> op;
        if (op == "pass") 
        {
            s >> spv >> entry >> stage >> w >> h; bs.clear(); outs.clear(); push.clear();
            if (texs.size() > 60)                         // (the HUD scenes have hundreds: read again when needed)
            { for (auto &t : texs) { DestroyImageView(dev, t.second.v, 0); DestroyImage(dev, t.second.i, 0); FreeMemory(dev, t.second.m, 0); } texs.clear(); }
        }
        else if (op == "ubo") { Bind b{}; std::string f; s >> b.b >> f; auto d = Read(f); Buf u = MakeBuf(d.size() + 16, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT); memcpy(u.p, d.data(), d.size()); b.t = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; b.u = u.b; bs.push_back(b); }
        else if (op == "push") { std::string f; s >> f; push = Read(f); }
        else if (op == "tex") { Bind b{}; std::string f; uint32_t a, c; s >> b.set >> b.b >> f >> a >> c; b.t = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE; b.i = &Tex(f, a, c); bs.push_back(b); }
        else if (op == "samp") { Bind b{}; s >> b.set >> b.b; b.t = VK_DESCRIPTOR_TYPE_SAMPLER; b.s = smp[1]; bs.push_back(b); }
        else if (op == "csamp") { Bind b{}; std::string f, m; uint32_t a, c; s >> b.set >> b.b >> f >> a >> c >> m; b.t = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; b.i = &Tex(f, a, c); b.s = smp[m == "lin"]; bs.push_back(b); }
        else if (op == "out") { Out o; std::string f = "rgba32f"; s >> o.b >> o.file >> f; o.f = f == "rgba8" ? VK_FORMAT_R8G8B8A8_UNORM : f == "rgba16f" ? VK_FORMAT_R16G16B16A16_SFLOAT : f == "r32f" ? VK_FORMAT_R32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT; o.bpp = f == "rgba8" || f == "r32f" ? 4 : f == "rgba16f" ? 8 : 16; outs.push_back(o); }
        else if (op == "run")
        {
            const bool frag = stage == "frag"; const VkShaderStageFlags sf = frag ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_COMPUTE_BIT;
            std::vector<Img> oi; for (auto &o : outs) { oi.push_back(MakeImg(w, h, o.f, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | (frag ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_STORAGE_BIT))); }
            if (!frag) for (size_t k = 0; k < outs.size(); k++) { Bind b{}; b.b = outs[k].b; b.t = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; b.i = &oi[k]; bs.push_back(b); }
            uint32_t ns = 0; for (auto &b : bs) ns = std::max(ns, b.set + 1); std::vector<VkDescriptorSetLayout> sl(ns);
            for (uint32_t k = 0; k < ns; k++) { std::vector<VkDescriptorSetLayoutBinding> lb; for (auto &b : bs) if (b.set == k) lb.push_back({ b.b, b.t, 1, sf, 0 }); VkDescriptorSetLayoutCreateInfo ci{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; ci.bindingCount = lb.size(); ci.pBindings = lb.data(); OK(CreateDescriptorSetLayout(dev, &ci, 0, &sl[k])); }
            VkPushConstantRange pc{ sf, 0, (uint32_t)push.size() }; VkPipelineLayoutCreateInfo li{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; li.setLayoutCount = ns; li.pSetLayouts = sl.data(); li.pushConstantRangeCount = push.empty() ? 0 : 1; li.pPushConstantRanges = &pc; VkPipelineLayout pl; OK(CreatePipelineLayout(dev, &li, 0, &pl));
            VkDescriptorPoolSize ps[5] = { { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8 }, { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 32 }, { VK_DESCRIPTOR_TYPE_SAMPLER, 8 }, { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 32 }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 8 } };
            VkDescriptorPoolCreateInfo dp{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; dp.maxSets = 8; dp.poolSizeCount = 5; dp.pPoolSizes = ps; VkDescriptorPool dpool; OK(CreateDescriptorPool(dev, &dp, 0, &dpool));
            std::vector<VkDescriptorSet> ds(ns); VkDescriptorSetAllocateInfo da{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO }; da.descriptorPool = dpool; da.descriptorSetCount = ns; da.pSetLayouts = sl.data(); OK(AllocateDescriptorSets(dev, &da, ds.data()));
            for (auto &b : bs) { VkDescriptorImageInfo im{ b.s, b.i ? b.i->v : VK_NULL_HANDLE, GEN }; VkDescriptorBufferInfo bu{ b.u, 0, VK_WHOLE_SIZE }; VkWriteDescriptorSet wr{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET }; wr.dstSet = ds[b.set]; wr.dstBinding = b.b; wr.descriptorCount = 1; wr.descriptorType = b.t; wr.pImageInfo = &im; wr.pBufferInfo = &bu; UpdateDescriptorSets(dev, 1, &wr, 0, 0); }
            VkPipeline p; VkRenderPass rp = 0; VkFramebuffer fb = 0;
            VkPipelineShaderStageCreateInfo st[2] = {}; st[0].sType = st[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            if (!frag) { st[0].stage = VK_SHADER_STAGE_COMPUTE_BIT; st[0].module = Mod(spv); st[0].pName = entry.c_str(); VkComputePipelineCreateInfo ci{ VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO }; ci.stage = st[0]; ci.layout = pl; OK(CreateComputePipelines(dev, 0, 1, &ci, 0, &p)); }
            else
            {
                std::vector<VkAttachmentDescription> ad; std::vector<VkAttachmentReference> ar; std::vector<VkImageView> av; std::vector<VkPipelineColorBlendAttachmentState> ab;
                for (auto &i : oi) { VkAttachmentDescription a{}; a.format = i.f; a.samples = VK_SAMPLE_COUNT_1_BIT; a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE; a.finalLayout = GEN; ar.push_back({ (uint32_t)ad.size(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL }); ad.push_back(a); av.push_back(i.v); VkPipelineColorBlendAttachmentState b{}; b.colorWriteMask = 15; ab.push_back(b); }
                VkSubpassDescription sd{}; sd.colorAttachmentCount = ar.size(); sd.pColorAttachments = ar.data(); VkRenderPassCreateInfo ri{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO }; ri.attachmentCount = ad.size(); ri.pAttachments = ad.data(); ri.subpassCount = 1; ri.pSubpasses = &sd; OK(CreateRenderPass(dev, &ri, 0, &rp));
                VkFramebufferCreateInfo fi{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO }; fi.renderPass = rp; fi.attachmentCount = av.size(); fi.pAttachments = av.data(); fi.width = w; fi.height = h; fi.layers = 1; OK(CreateFramebuffer(dev, &fi, 0, &fb));
                st[0].stage = VK_SHADER_STAGE_VERTEX_BIT; st[0].module = Mod(vsF); st[0].pName = "main"; st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; st[1].module = Mod(spv); st[1].pName = entry.c_str();
                VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO }; VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO }; ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
                VkViewport vp{ 0, 0, (float)w, (float)h, 0, 1 }; VkRect2D sc{ {}, { w, h } }; VkPipelineViewportStateCreateInfo vs{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO }; vs.viewportCount = vs.scissorCount = 1; vs.pViewports = &vp; vs.pScissors = &sc;
                VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO }; rs.lineWidth = 1; VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO }; ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineColorBlendStateCreateInfo bl{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO }; bl.attachmentCount = ab.size(); bl.pAttachments = ab.data();
                VkGraphicsPipelineCreateInfo g{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO }; g.stageCount = 2; g.pStages = st; g.pVertexInputState = &vi; g.pInputAssemblyState = &ia; g.pViewportState = &vs; g.pRasterizationState = &rs; g.pMultisampleState = &ms; g.pColorBlendState = &bl; g.layout = pl; g.renderPass = rp; OK(CreateGraphicsPipelines(dev, 0, 1, &g, 0, &p));
            }
            size_t tot = 0; for (auto &o : outs) tot += (size_t)w * h * o.bpp; Buf rb = MakeBuf(tot, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            Begin(); const auto bp = frag ? VK_PIPELINE_BIND_POINT_GRAPHICS : VK_PIPELINE_BIND_POINT_COMPUTE;
            if (!frag) for (auto &i : oi) Bar(i.i, VK_IMAGE_LAYOUT_UNDEFINED, GEN);
            if (ns) CmdBindDescriptorSets(cb, bp, pl, 0, ns, ds.data(), 0, 0); if (!push.empty()) CmdPushConstants(cb, pl, sf, 0, push.size(), push.data());
            if (frag) { std::vector<VkClearValue> cv(oi.size()); VkRenderPassBeginInfo b{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO }; b.renderPass = rp; b.framebuffer = fb; b.renderArea.extent = { w, h }; b.clearValueCount = cv.size(); b.pClearValues = cv.data(); CmdBeginRenderPass(cb, &b, VK_SUBPASS_CONTENTS_INLINE); CmdBindPipeline(cb, bp, p); CmdDraw(cb, 3, 1, 0, 0); CmdEndRenderPass(cb); }
            else { CmdBindPipeline(cb, bp, p); CmdDispatch(cb, (w + 7) / 8, (h + 7) / 8, 1); }
            size_t off = 0; for (size_t k = 0; k < oi.size(); k++) { Bar(oi[k].i, GEN, GEN); VkBufferImageCopy c{}; c.bufferOffset = off; c.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 }; c.imageExtent = { w, h, 1 }; CmdCopyImageToBuffer(cb, oi[k].i, GEN, rb.b, 1, &c); off += (size_t)w * h * outs[k].bpp; }
            End(); off = 0;
            for (size_t k = 0; k < oi.size(); k++)       // always written as 32-bit float RGBA
            {
                const size_t n = (size_t)w * h; std::vector<float> d(n * 4, 0.0f); const char *p8 = rb.p + off;
                for (size_t j = 0; j < n; j++) for (int c = 0; c < 4; c++)
                {
                    float &v = d[j * 4 + c];
                    if (outs[k].f == VK_FORMAT_R8G8B8A8_UNORM) v = (uint8_t)p8[j * 4 + c] / 255.0f;
                    else if (outs[k].f == VK_FORMAT_R32_SFLOAT) { if (!c) memcpy(&v, p8 + j * 4, 4); }
                    else if (outs[k].f == VK_FORMAT_R16G16B16A16_SFLOAT)
                    {
                        uint16_t f; memcpy(&f, p8 + (j * 4 + c) * 2, 2); const int e = f >> 10 & 31, m = f & 1023;
                        v = e == 31 ? (m ? NAN : INFINITY) : e ? ldexpf(1024 + m, e - 25) : ldexpf(m, -24); if (f & 0x8000) v = -v;
                    }
                    else memcpy(&v, p8 + (j * 4 + c) * 4, 4);
                }
                FILE *f = fopen(outs[k].file.c_str(), "wb"); fwrite(d.data(), 4, d.size(), f); fclose(f); off += n * outs[k].bpp;
                DestroyImageView(dev, oi[k].v, 0); DestroyImage(dev, oi[k].i, 0); FreeMemory(dev, oi[k].m, 0); texs.erase(outs[k].file);
            }
            DestroyBuffer(dev, rb.b, 0); FreeMemory(dev, rb.m, 0); DestroyDescriptorPool(dev, dpool, 0);
        }
    }
    return 0;
}
