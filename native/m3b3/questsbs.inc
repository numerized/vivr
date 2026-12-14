#include "questsbs_spv.h"

#define QSBS_IMAGES 6u
#define QSBS_PER_TARGET 3u

struct qsbs_push
{
    uint32_t base;
    uint32_t tex_w;
    uint32_t eye_w;
    uint32_t eye_h;
    uint32_t guard;
    uint32_t out_w;
    uint32_t out_h;
    uint32_t reserved;
};

static VkPipelineLayout g_qsbs_layout = VK_NULL_HANDLE;
static VkPipeline g_qsbs_pipe = VK_NULL_HANDLE;
static VkDescriptorSet g_qsbs_set[QSBS_IMAGES];
static void *g_qsbs_mapped[QSBS_IMAGES];

static void quest_sbs_init(VkDevice device, VmaAllocator allocator)
{
    if (!g_vr_eye || g_vr_eye_buffer == VK_NULL_HANDLE)
    {
        flog(QUEST_LOG, "quest: no eye images, so no side-by-side picture: the TV picture stays flat\n");
        return;
    }
    VkDescriptorSetLayoutBinding b[2] = {};
    b[0].binding = 0;
    b[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    b[0].descriptorCount = 1;
    b[0].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    b[1].binding = 1;
    b[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    b[1].descriptorCount = 1;
    b[1].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    VkDescriptorSetLayoutCreateInfo lci = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    lci.bindingCount = 2;
    lci.pBindings = b;
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    VkPushConstantRange range = {VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(qsbs_push)};
    VkPipelineLayoutCreateInfo pci = {VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pci.setLayoutCount = 1;
    pci.pSetLayouts = &dsl;
    pci.pushConstantRangeCount = 1;
    pci.pPushConstantRanges = &range;
    VkShaderModuleCreateInfo smi = {VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = g_questsbs_spv_words * 4u;
    smi.pCode = g_questsbs_spv;
    VkShaderModule module = VK_NULL_HANDLE;
    lsfg_heap_scope(1);
    bool ok = vkCreateDescriptorSetLayout(device, &lci, nullptr, &dsl) == VK_SUCCESS &&
              vkCreatePipelineLayout(device, &pci, nullptr, &g_qsbs_layout) == VK_SUCCESS &&
              vkCreateShaderModule(device, &smi, nullptr, &module) == VK_SUCCESS;
    if (ok)
    {
        VkComputePipelineCreateInfo ci = {VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        ci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        ci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        ci.stage.module = module;
        ci.stage.pName = "main";
        ci.layout = g_qsbs_layout;
        ok = vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &ci, nullptr, &g_qsbs_pipe) == VK_SUCCESS;
    }
    lsfg_heap_scope(-1);
    VkDescriptorPool pool = VK_NULL_HANDLE;
    if (ok)
    {
        VkDescriptorPoolSize ps[2] = {{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, QSBS_IMAGES},
                                      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, QSBS_IMAGES}};
        VkDescriptorPoolCreateInfo ci = {VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        ci.maxSets = QSBS_IMAGES;
        ci.poolSizeCount = 2;
        ci.pPoolSizes = ps;
        ok = vkCreateDescriptorPool(device, &ci, nullptr, &pool) == VK_SUCCESS;
    }
    uint32_t made = 0;
    for (uint32_t i = 0; ok && i < QSBS_IMAGES; i++)
    {
        VkImage image = VK_NULL_HANDLE;
        VmaAllocation allocation = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        ok = post_create_image(device, allocator, true, &image, &allocation, &view, &g_qsbs_mapped[i]);
        if (!ok)
            break;
        VkDescriptorSetAllocateInfo ai = {VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &dsl;
        ok = vkAllocateDescriptorSets(device, &ai, &g_qsbs_set[i]) == VK_SUCCESS;
        if (!ok)
            break;
        VkDescriptorBufferInfo bi = {g_vr_eye_buffer, 0, VK_WHOLE_SIZE};
        VkDescriptorImageInfo ii = {VK_NULL_HANDLE, view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w[2] = {};
        w[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = g_qsbs_set[i];
        w[0].dstBinding = 0;
        w[0].descriptorCount = 1;
        w[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w[0].pBufferInfo = &bi;
        w[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[1].dstSet = g_qsbs_set[i];
        w[1].dstBinding = 1;
        w[1].descriptorCount = 1;
        w[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w[1].pImageInfo = &ii;
        vkUpdateDescriptorSets(device, 2, w, 0, nullptr);
        made++;
    }
    g_qsbs_ready = ok && made == QSBS_IMAGES;
    flog(QUEST_LOG, "quest: side-by-side picture, %u of %u images of %ux%u -> %s\n", (unsigned)made,
         (unsigned)QSBS_IMAGES, (unsigned)POST_W, (unsigned)POST_H,
         g_qsbs_ready ? "ready" : "FAILED: the TV picture stays flat");
    vr_log_free_dmem("after the Quest's side-by-side images");
}

static uint32_t quest_sbs_index(uint32_t target, uint32_t order)
{
    return (target & 1u) * QSBS_PER_TARGET + (order < QSBS_PER_TARGET ? order : QSBS_PER_TARGET - 1u);
}

static void quest_sbs_record(VkCommandBuffer cmd, uint64_t frame, uint32_t target, uint32_t order)
{
    if (!g_qsbs_ready || !g_quest_stereo)
        return;
    qsbs_push pc = {};
    pc.tex_w = 2u * g_vr_eye_w + 3u * g_vr_guard;
    pc.eye_w = g_vr_eye_w;
    pc.eye_h = g_vr_eye_h;
    pc.guard = g_vr_guard;
    pc.base = (uint32_t)(frame % VR_EYES) * pc.tex_w * pc.eye_h;
    pc.out_w = POST_W;
    pc.out_h = POST_H;
    const VkDescriptorSet set = g_qsbs_set[quest_sbs_index(target, order)];
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_qsbs_pipe);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, g_qsbs_layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, g_qsbs_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
    vkCmdDispatch(cmd, (POST_W + 7u) / 8u, (POST_H + 7u) / 8u, 1u);
    g_blk_dispatches++;
    g_qsbs_recorded++;
}

static const void *quest_sbs_image(uint32_t target, uint32_t order)
{
    return g_qsbs_mapped[quest_sbs_index(target, order)];
}
