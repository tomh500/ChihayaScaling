#pragma once
#include "Phases.h"
#include "screen.spv.h"
#include "enhance.spv.h"
#include "lanczosPlus.spv.h"
#include "lanczos.spv.h"
#include "bicubic.spv.h"
#include "easu.spv.h"
#include "rcas.spv.h"
#include "nis.spv.h"
#include <span>

namespace chihaya {
static void checkVk(VkResult);

// Single in-flight frame. Uniform writes and temporary image reuse follow the output fence.
struct VulkanFilters {
    VkDevice device{};
    VkExtent2D size{};
    VkRect2D content{};
    VkRenderPass pass{};
    VkSampler sampler{};
    VkDescriptorSetLayout bindings{};
    VkDescriptorPool pool{};
    VkDescriptorSet sets[2]{};
    VkPipelineLayout layout{};
    // 前面各项与 ScaleFilter 从 Enhance 起的顺序相同，末项仅给 FSR 第二遍使用。
    static constexpr unsigned rcasIndex=unsigned(ScaleFilter::Lanczos)-unsigned(ScaleFilter::Enhance)+1;
    VkPipeline pipelines[rcasIndex+1]{};
    VkImage intermediate{};
    VkDeviceMemory local{},host{};
    VkBuffer uniform{};
    float* mapped{};
    VkDeviceSize stride{};
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> frames;
    VkFormat format=VK_FORMAT_B8G8R8A8_UNORM;

    ~VulkanFilters() {
        if (!device) {
            return;
        }
        for (auto p:pipelines) vkDestroyPipeline(device,p,nullptr);
        vkDestroyPipelineLayout(device,layout,nullptr);
        vkDestroyDescriptorPool(device,pool,nullptr);
        vkDestroyDescriptorSetLayout(device,bindings,nullptr);
        vkDestroySampler(device,sampler,nullptr);
        for (auto f:frames) vkDestroyFramebuffer(device,f,nullptr);
        for (auto v:views) vkDestroyImageView(device,v,nullptr);
        vkDestroyRenderPass(device,pass,nullptr);
        if (mapped) {
            vkUnmapMemory(device,host);
        }
        vkDestroyBuffer(device,uniform,nullptr);
        vkFreeMemory(device,host,nullptr);
        vkDestroyImage(device,intermediate,nullptr);
        vkFreeMemory(device,local,nullptr);
    }

    void attach(VkImage image,bool target) {
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=image;
        view.viewType=VK_IMAGE_VIEW_TYPE_2D;
        view.format=format;
        view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        views.emplace_back();
        checkVk(vkCreateImageView(device,&view,nullptr,&views.back()));
        if (!target) {
            return;
        }
        VkFramebufferCreateInfo f{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        f.renderPass=pass;
        f.attachmentCount=f.layers=1;
        f.pAttachments=&views.back();
        auto extent=size;
        if (image==intermediate) {
            extent=content.extent;
        }
        f.width=extent.width;
        f.height=extent.height;
        frames.emplace_back();
        checkVk(vkCreateFramebuffer(device,&f,nullptr,&frames.back()));
    }

    void init(auto& s,VkPhysicalDevice physical) {
        device=s.device;
        size=s.size;
        content=s.content;
        VkAttachmentDescription color{};
        color.format=format;
        color.samples=VK_SAMPLE_COUNT_1_BIT;
        color.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
        color.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        color.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        color.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference ref{0,color.finalLayout};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount=1;
        sub.pColorAttachments=&ref;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=rp.subpassCount=1;
        rp.pAttachments=&color;
        rp.pSubpasses=&sub;
        checkVk(vkCreateRenderPass(device,&rp,nullptr,&pass));

        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType=VK_IMAGE_TYPE_2D;
        image.format=format;
        image.extent={content.extent.width,content.extent.height,1};
        image.mipLevels=image.arrayLayers=1;
        image.samples=VK_SAMPLE_COUNT_1_BIT;
        image.usage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        checkVk(vkCreateImage(device,&image,nullptr,&intermediate));
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(device,intermediate,&req);
        s.allocate(req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,local);
        checkVk(vkBindImageMemory(device,intermediate,local,0));
        attach(s.image,false);
        attach(intermediate,true);
        for (auto target:s.targets) attach(target,true);

        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter=si.minFilter=VK_FILTER_LINEAR;
        si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        checkVk(vkCreateSampler(device,&si,nullptr,&sampler));
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(physical,&props);
        stride=std::max<VkDeviceSize>(16,props.limits.minUniformBufferOffsetAlignment);
        VkBufferCreateInfo bc{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bc.size=stride*2+4096;
        bc.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
        checkVk(vkCreateBuffer(device,&bc,nullptr,&uniform));
        vkGetBufferMemoryRequirements(device,uniform,&req);
        s.allocate(req,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,host);
        checkVk(vkBindBufferMemory(device,uniform,host,0));
        void* ptr{};
        checkVk(vkMapMemory(device,host,0,bc.size,0,&ptr));
        mapped=static_cast<float*>(ptr);
        std::memset(ptr,0,bc.size);
        for (int i=0;i<128;++i)
            for (int j=0;j<6;++j) mapped[stride/2+i*8+j]=phases[i][j]/10000.f;

        constexpr auto sampled=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, samp=VK_DESCRIPTOR_TYPE_SAMPLER,
                       ubo=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        constexpr auto frag=VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutBinding fields[]={{0,sampled,1,frag},{1,samp,1,frag},{2,ubo,1,frag},{3,ubo,1,frag}};
        VkDescriptorSetLayoutCreateInfo b{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,nullptr,0,4,fields};
        checkVk(vkCreateDescriptorSetLayout(device,&b,nullptr,&bindings));
        VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,nullptr,0,1,&bindings};
        checkVk(vkCreatePipelineLayout(device,&pl,nullptr,&layout));
        VkDescriptorPoolSize counts[]={{sampled,2},{samp,2},{ubo,4}};
        VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,nullptr,0,2,3,counts};
        checkVk(vkCreateDescriptorPool(device,&dp,nullptr,&pool));
        VkDescriptorSetLayout layouts[]={bindings,bindings};
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,nullptr,pool,2,layouts};
        checkVk(vkAllocateDescriptorSets(device,&ai,sets));
        for (int i=0;i<2;++i) {
            auto dims=s.input;
            if (i) {
                dims=content.extent;
            }
            mapped[i*stride/4]=float(dims.width);
            mapped[i*stride/4+1]=float(dims.height);
            VkDescriptorImageInfo tex{sampler,views[i],VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorBufferInfo options{uniform,i*stride,16},table{uniform,2*stride,4096};
            constexpr auto write=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            VkWriteDescriptorSet writes[]={{write,nullptr,sets[i],0,0,1,sampled,&tex},
                                           {write,nullptr,sets[i],1,0,1,samp,&tex},
                                           {write,nullptr,sets[i],2,0,1,ubo,nullptr,&options},
                                           {write,nullptr,sets[i],3,0,1,ubo,nullptr,&table}};
            vkUpdateDescriptorSets(device,4,writes,0,nullptr);
        }
    }

    VkPipeline pipeline(unsigned id) {
        if (pipelines[id]) {
            return pipelines[id];
        }
        struct Shader {const char* entry; std::span<const uint32_t> code;};
        static const Shader shaders[]={{"enhance",shader_enhance},{"lanczosPlus",shader_lanczosPlus},
            {"bicubic",shader_bicubic},{"easu",shader_easu},{"nis",shader_nis},
            {"lanczos",shader_lanczos},{"rcas",shader_rcas}};
        static_assert(std::size(shaders)==rcasIndex+1);
        const Shader pair[]={{"screen",shader_screen},shaders[id]};
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i=0;i<2;++i) {
            auto& stage=stages[i];
            stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stage.stage=VK_SHADER_STAGE_VERTEX_BIT;
            if (i) {
                stage.stage=VK_SHADER_STAGE_FRAGMENT_BIT;
            }
            stage.pName=pair[i].entry;
            VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,0,
                                             pair[i].code.size_bytes(),pair[i].code.data()};
            auto result=vkCreateShaderModule(device,&module,nullptr,&stage.module);
            if (result!=VK_SUCCESS && i) {
                vkDestroyShaderModule(device,stages[0].module,nullptr);
            }
            checkVk(result);
        }
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkViewport viewport{float(content.offset.x),float(content.offset.y),float(content.extent.width),float(content.extent.height),0,1};
        if (id==3) {
            viewport.x=viewport.y=0;
        }
        VkRect2D rect{{0,0},size};
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,nullptr,0,1,&viewport,1,&rect};
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.lineWidth=1;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState rgba{};
        rgba.colorWriteMask=15;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount=1;
        blend.pAttachments=&rgba;
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount=2;
        info.pStages=stages;
        info.pVertexInputState=&vi;
        info.pInputAssemblyState=&ia;
        info.pViewportState=&vp;
        info.pRasterizationState=&rs;
        info.pMultisampleState=&ms;
        info.pColorBlendState=&blend;
        info.layout=layout;
        info.renderPass=pass;
        auto result=vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&info,nullptr,&pipelines[id]);
        for (auto& stage:stages) vkDestroyShaderModule(device,stage.module,nullptr);
        checkVk(result);
        return pipelines[id];
    }

    void draw(VkCommandBuffer cmd,unsigned index,VkImage target,ScaleFilter filter,float strength) {
        mapped[2]=mapped[stride/4+2]=strength;
        auto render=[&](unsigned id,unsigned set,bool last) {
            VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            begin.renderPass=pass;
            begin.framebuffer=frames[0];
            begin.renderArea.extent=content.extent;
            if (last) {
                begin.framebuffer=frames[index+1];
                begin.renderArea.extent=size;
            }
            VkClearValue clear{};
            clear.color.float32[3]=1;
            begin.clearValueCount=1;
            begin.pClearValues=&clear;
            vkCmdBeginRenderPass(cmd,&begin,VK_SUBPASS_CONTENTS_INLINE);
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline(id));
            vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&sets[set],0,nullptr);
            vkCmdDraw(cmd,3,1,0,0);
            vkCmdEndRenderPass(cmd);
            VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            b.srcAccessMask=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
            b.oldLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            b.image=intermediate;
            VkPipelineStageFlags stage=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            if (last) {
                b.dstAccessMask=0;
                b.newLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
                b.image=target;
                stage=VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
            }
            b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                stage,
                0,0,nullptr,0,nullptr,1,&b);
        };
        bool fsr=filter==ScaleFilter::Fsr;
        render(unsigned(filter)-unsigned(ScaleFilter::Enhance),0,!fsr);
        if (fsr) {
            render(rcasIndex,1,true);
        }
    }
};
}
