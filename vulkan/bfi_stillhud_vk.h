// vulkan/bfi_stillhud_vk.h -- a HUD found from the picture, where the HUD capture found none (1.0.80 t49; shaders/stillhud.comp).
// At the game's present, right after its motion was written (gvk::AtPresent): two small passes over the motion texture, once per game frame.
#pragma once
struct StillHudVk
{
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE; VkPipelineLayout pl = VK_NULL_HANDLE; VkPipeline pso[2] = {}; VkSampler lin = VK_NULL_HANDLE;
    VkDescriptorPool pool = VK_NULL_HANDLE; VkDescriptorSet set[kStage] = {};
    VkImage count = VK_NULL_HANDLE; VkDeviceMemory mem = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; uint32_t cW = 0, cH = 0;   // how often each place looked like HUD
    bool failed = false, first = true;
    bool Init(DeviceData *d)
    {
        if (pso[1]) return true;
        if (failed) return false;
        VkDevice dv = d->device;
        VkSamplerCreateInfo si = { VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO }; si.magFilter = si.minFilter = VK_FILTER_LINEAR; si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VkDescriptorSetLayoutBinding b[4] = {};
        for (uint32_t i = 0; i < 4; i++) b[i] = { i, i >= 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr };
        VkDescriptorSetLayoutCreateInfo li = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO }; li.bindingCount = 4; li.pBindings = b;
        VkPushConstantRange pr = { VK_SHADER_STAGE_COMPUTE_BIT, 0, 16 };
        VkPipelineLayoutCreateInfo pi = { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO }; pi.setLayoutCount = 1; pi.pSetLayouts = &dsl; pi.pushConstantRangeCount = 1; pi.pPushConstantRanges = &pr;
        VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kStage }, { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 2 * kStage } };
        VkDescriptorPoolCreateInfo dp = { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO }; dp.maxSets = kStage; dp.poolSizeCount = 2; dp.pPoolSizes = ps;
        bool ok = d->CreateSampler(dv, &si, nullptr, &lin) == VK_SUCCESS && d->CreateDescriptorSetLayout(dv, &li, nullptr, &dsl) == VK_SUCCESS &&
                  d->CreatePipelineLayout(dv, &pi, nullptr, &pl) == VK_SUCCESS && d->CreateDescriptorPool(dv, &dp, nullptr, &pool) == VK_SUCCESS;
        if (ok)
        {
            VkDescriptorSetLayout l[kStage]; for (auto &x : l) x = dsl;
            VkDescriptorSetAllocateInfo ai = { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO }; ai.descriptorPool = pool; ai.descriptorSetCount = kStage; ai.pSetLayouts = l;
            VkPipeline p0 = VK_NULL_HANDLE, p1 = VK_NULL_HANDLE;
            ok = d->AllocateDescriptorSets(dv, &ai, set) == VK_SUCCESS;
            VkShaderModule m0 = ok ? MakeShader(d, kStillHud0Spv, sizeof(kStillHud0Spv)) : VK_NULL_HANDLE, m1 = ok ? MakeShader(d, kStillHud1Spv, sizeof(kStillHud1Spv)) : VK_NULL_HANDLE;
            if (m0) p0 = MakeComputePipeline(d, pl, m0);
            if (m1) p1 = MakeComputePipeline(d, pl, m1);
            ok = p0 && p1;
            if (ok) { pso[0] = p0; pso[1] = p1; }
        }
        failed = !ok;
        return ok;
    }
    // The images it counts in: gone with the swap chain (the queues are idle)
    void Drop(DeviceData *d)
    {
        if (view) d->DestroyImageView(d->device, view, nullptr);
        if (count) d->DestroyImage(d->device, count, nullptr);
        if (mem) d->FreeMemory(d->device, mem, nullptr);
        view = VK_NULL_HANDLE; count = VK_NULL_HANDLE; mem = VK_NULL_HANDLE; cW = cH = 0; first = true;
    }
    bool Ensure(DeviceData *d, uint32_t w, uint32_t h)
    {
        if (!Init(d)) return false;
        if (count) return cW == w && cH == h;
        VkImageCreateInfo ii = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_R32_UINT; ii.extent = { w, h, 1 }; ii.mipLevels = 1; ii.arrayLayers = 1;
        ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_OPTIMAL; ii.usage = VK_IMAGE_USAGE_STORAGE_BIT;
        if (!CreateImageMem(d, ii, &count, &mem)) { Drop(d); failed = true; return false; }
        VkImageViewCreateInfo vi = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        vi.image = count; vi.viewType = VK_IMAGE_VIEW_TYPE_2D; vi.format = ii.format; vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        if (d->CreateImageView(d->device, &vi, nullptr, &view) != VK_SUCCESS) { view = VK_NULL_HANDLE; Drop(d); failed = true; return false; }
        cW = w; cH = h; first = true;
        return true;
    }
    // After Ensure. cur, before: the two frames' views (to be sampled); flow: this frame's motion, just written, in GENERAL. s: the slot, whose
    // set no command buffer under way uses. linear: scRGB
    void Record(DeviceData *d, VkCommandBuffer cb, uint32_t s, VkImageView cur, VkImageView before, VkImageView flow, uint32_t W, uint32_t H, bool linear)
    {
        const VkImageLayout S = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, G = VK_IMAGE_LAYOUT_GENERAL;
        VkDescriptorImageInfo ii[4] = { { lin, cur, S }, { lin, before, S }, { VK_NULL_HANDLE, flow, G }, { VK_NULL_HANDLE, view, G } };
        VkWriteDescriptorSet w[4] = {};
        for (uint32_t i = 0; i < 4; i++)
        {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET; w[i].dstSet = set[s]; w[i].dstBinding = i; w[i].descriptorCount = 1;
            w[i].descriptorType = i >= 2 ? VK_DESCRIPTOR_TYPE_STORAGE_IMAGE : VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; w[i].pImageInfo = &ii[i];
        }
        d->UpdateDescriptorSets(d->device, 4, w, 0, nullptr);
        struct { uint32_t flags, first; float w, h; } pc = { linear ? 1u : 0u, first ? 1u : 0u, (float)W, (float)H };
        if (first)
        {
            VkImageMemoryBarrier b = ImgBarrier(count, VK_IMAGE_LAYOUT_UNDEFINED, G, 0, VK_ACCESS_SHADER_WRITE_BIT);
            d->CmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
            first = false;
        }
        VkMemoryBarrier m = { VK_STRUCTURE_TYPE_MEMORY_BARRIER }; m.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT; m.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
        d->CmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &set[s], 0, nullptr);
        for (int k = 0; k < 2; k++)
        {
            d->CmdPipelineBarrier(cb, k ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &m, 0, nullptr, 0, nullptr);
            m.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            d->CmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pso[k]);
            d->CmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
            d->CmdDispatch(cb, (cW + 7) / 8, (cH + 7) / 8, 1);
        }
    }
};
