#pragma once
#include "Settings.h"
#include "Generation.h"
#include "evaluate.spv.h"
#include "convolution.spv.h"
#include "matchCells.spv.h"
#include "inputPlanes.spv.h"
#include "convolutionPlus.spv.h"
#include "convolutionUnit.spv.h"
#include "detectHud.spv.h"
#include "lockHud.spv.h"
#include "compose.spv.h"

namespace chihaya {
// The model loader supplies only the CPU plan and weights. The output fence
// guards all mapped writes, descriptor reuse and timestamp reads.
struct VulkanGraph {
    Network* net{};
    VkDevice d{};
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkDescriptorPool pool{};
    VkDescriptorSet set{};
    VkPipeline kernels[9]{};
    VkQueryPool queries{};
    VkImage images[3]{};
    VkImageView views[3]{};
    VkDeviceMemory pixels[3]{};
    enum {Weights,Arena,History,Output,Previous,Mask,WeightUpload,Count};
    VkDeviceSize weightBytes{};
    VkBuffer buffers[Count]{};
    VkDeviceMemory memory[Count]{};
    void* previous{};
    uint32_t w{},h{};
    double period{},pair{},mid{},extra{};
    int pendingPhase{},timingMode{};
    bool pending=false,first=true,hud=false;

    ~VulkanGraph() {
        if (!d) {
            return;
        }
        if (previous) {
            vkUnmapMemory(d,memory[Previous]);
        }
        for (auto k:kernels) vkDestroyPipeline(d,k,nullptr);
        vkDestroyQueryPool(d,queries,nullptr);
        vkDestroyPipelineLayout(d,layout,nullptr);
        vkDestroyDescriptorPool(d,pool,nullptr);
        vkDestroyDescriptorSetLayout(d,bindings,nullptr);
        for (int i=0;i<3;++i) {
            vkDestroyImageView(d,views[i],nullptr);
            vkDestroyImage(d,images[i],nullptr);
            vkFreeMemory(d,pixels[i],nullptr);
        }
        for (int i=0;i<Count;++i) {
            vkDestroyBuffer(d,buffers[i],nullptr);
            vkFreeMemory(d,memory[i],nullptr);
        }
    }

    void init(auto& s,Network& n,const Config& cfg) {
        net=&n;
        d=s.device;
        w=s.input.width;
        h=s.input.height;
        hud=cfg.staticHud;
        if (cfg.implementationStandard==2147483647) {
            timingMode=1;
        }
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(s.physical,&props);
        period=props.limits.timestampPeriod/1e6;
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,nullptr,0,VK_QUERY_TYPE_TIMESTAMP,3};
        checkVk(vkCreateQueryPool(d,&qi,nullptr,&queries));
        auto buffer=[&](int i,VkDeviceSize bytes,const void* data=nullptr) {
            VkBufferCreateInfo b{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            b.size=bytes;
            b.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            if (i<Previous) {
                if (bytes>props.limits.maxStorageBufferRange) {
                    throw std::runtime_error("engine.gpuInit");
                }
                b.usage|=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            }
            checkVk(vkCreateBuffer(d,&b,nullptr,&buffers[i]));
            VkMemoryRequirements req{};
            vkGetBufferMemoryRequirements(d,buffers[i],&req);
            bool mapped=data || i==Previous;
            VkMemoryPropertyFlags flags=VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
            if (mapped) {
                flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            }
            s.allocate(req,flags,memory[i]);
            checkVk(vkBindBufferMemory(d,buffers[i],memory[i],0));
            if (mapped) {
                void* ptr{};
                checkVk(vkMapMemory(d,memory[i],0,bytes,0,&ptr));
                if (data) {
                    std::memcpy(ptr,data,bytes);
                    vkUnmapMemory(d,memory[i]);
                } else {
                    previous=ptr;
                }
            }
        };
        auto mask=protectionMask(cfg.regions,w,h);
        if (mask.empty()) {
            mask.resize(w*h);
        }
        buffer(Mask,w*h,mask.data());
        buffer(Previous,w*h*4);
        buffer(Output,w*h*4);
        weightBytes=n.rawWeights.size()*4;
        buffer(WeightUpload,weightBytes,n.rawWeights.data());
        buffer(Weights,weightBytes);
        n.rawWeights={};
        buffer(Arena,n.arenaBytes);
        buffer(History,4*(w*h+((w+7)/8)*((h+7)/8)));
        for (int i=0;i<3;++i) {
            VkImageCreateInfo ic{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ic.imageType=VK_IMAGE_TYPE_2D;
            ic.format=VK_FORMAT_B8G8R8A8_UNORM;
            if (i==2) {
                ic.format=VK_FORMAT_R8_UNORM;
            }
            ic.extent={w,h,1};
            ic.mipLevels=ic.arrayLayers=1;
            ic.samples=VK_SAMPLE_COUNT_1_BIT;
            ic.usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            checkVk(vkCreateImage(d,&ic,nullptr,&images[i]));
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(d,images[i],&req);
            s.allocate(req,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,pixels[i]);
            checkVk(vkBindImageMemory(d,images[i],pixels[i],0));
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image=images[i];
            vi.viewType=VK_IMAGE_VIEW_TYPE_2D;
            vi.format=ic.format;
            vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            checkVk(vkCreateImageView(d,&vi,nullptr,&views[i]));
        }
        constexpr auto tex=VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,buf=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                       sampler=VK_DESCRIPTOR_TYPE_SAMPLER;
        constexpr auto cs=VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorType types[]={tex,tex,buf,buf,tex,buf,sampler,buf,buf,buf};
        VkDescriptorSetLayoutBinding fields[10]{};
        for (unsigned i=0;i<10;++i) fields[i]={i,types[i],1,cs};
        VkDescriptorSetLayoutCreateInfo bi{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,nullptr,0,10,fields};
        checkVk(vkCreateDescriptorSetLayout(d,&bi,nullptr,&bindings));
        VkPushConstantRange range{cs,0,96};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,nullptr,0,1,&bindings,1,&range};
        checkVk(vkCreatePipelineLayout(d,&li,nullptr,&layout));
        VkDescriptorPoolSize counts[]={{tex,3},{buf,6},{sampler,1}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,nullptr,0,1,3,counts};
        checkVk(vkCreateDescriptorPool(d,&pi,nullptr,&pool));
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,nullptr,pool,1,&bindings};
        checkVk(vkAllocateDescriptorSets(d,&ai,&set));
        int slots[]={0,1,Weights,Arena,2,History,0,Arena,History,Output};
        for (unsigned i=0;i<10;++i) {
            VkImageView view=VK_NULL_HANDLE;
            if (types[i]==tex) {
                view=views[slots[i]];
            }
            VkDescriptorImageInfo image{s.filters->sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkDescriptorBufferInfo storage{buffers[slots[i]],0,VK_WHOLE_SIZE};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,i,0,1,types[i],&image,&storage};
            vkUpdateDescriptorSets(d,1,&write,0,nullptr);
        }
        std::span<const uint32_t> code[]={shader_evaluate,shader_convolution,shader_matchCells,shader_inputPlanes,
            shader_convolutionPlus,shader_convolutionUnit,shader_detectHud,shader_lockHud,shader_compose};
        const char* extra[]={"detectHud","lockHud","compose"};
        for (int i=0;i<9;++i) {
            // Windows Vulkan 共用两套卷积，切换时只改 CPU 上的分派表。
            if (i == unitStrideKernel || (i >= 6 && i < 8 && !hud)) {
                continue;
            }
            VkShaderModuleCreateInfo mi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,nullptr,0,code[i].size_bytes(),code[i].data()};
            VkComputePipelineCreateInfo ci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
            ci.layout=layout;
            ci.stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            ci.stage.stage=cs;
            if (i<6) {
                ci.stage.pName=graphKernels[i].name;
            } else {
                ci.stage.pName=extra[i-6];
            }
            checkVk(vkCreateShaderModule(d,&mi,nullptr,&ci.stage.module));
            auto result=vkCreateComputePipelines(d,VK_NULL_HANDLE,1,&ci,nullptr,&kernels[i]);
            vkDestroyShaderModule(d,ci.stage.module,nullptr);
            checkVk(result);
        }
    }
    void timing() {
        if (!timingMode) {
            if (!pending) {
                return;
            }
            uint64_t ticks[3]{};
            checkVk(vkGetQueryPoolResults(d,queries,0,3,sizeof ticks,ticks,8,VK_QUERY_RESULT_64_BIT));
            pair=(ticks[1]-ticks[0])*period;
            mid=(ticks[2]-ticks[1])*period;
            pending=false;
            return;
        }
        if (!pendingPhase) {
            return;
        }
        uint64_t ticks[3]{};
        unsigned count=2;
        if (pendingPhase==1) {
            count=3;
        }
        checkVk(vkGetQueryPoolResults(d,queries,0,count,sizeof ticks,ticks,8,VK_QUERY_RESULT_64_BIT));
        double ms=(ticks[1]-ticks[0])*period;
        if (pendingPhase==1) {
            pair=ms;
            mid=(ticks[2]-ticks[1])*period;
            extra=0;
        } else {
            // 每个附加相位只计实际执行的算子。四倍时发布第二、第三相位的均值。
            extra+=(ms-extra)/(pendingPhase-1);
        }
        pendingPhase=0;
    }
    VkBuffer run(VkCommandBuffer cmd,VkBuffer current,const void* last,int phase,int factor) {
        constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        auto barrier=[&](bool upload,bool final=false) {
            VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            b.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            VkPipelineStageFlags source=compute,destination=compute;
            if (upload) {
                b.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                source=VK_PIPELINE_STAGE_TRANSFER_BIT;
            }
            if (final) {
                b.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
                destination=VK_PIPELINE_STAGE_TRANSFER_BIT;
            }
            vkCmdPipelineBarrier(cmd,source,destination,0,1,&b,0,nullptr,0,nullptr);
        };
        if (phase==1) {
            if (first) {
                VkBufferCopy copy{0,0,weightBytes};
                vkCmdCopyBuffer(cmd,buffers[WeightUpload],buffers[Weights],1,&copy);
            }
            std::memcpy(previous,last,size_t(w)*h*4);
            if (first || !net->previousPair) {
                vkCmdFillBuffer(cmd,buffers[History],0,VK_WHOLE_SIZE,0);
            }
            VkBuffer inputs[]={buffers[Previous],current,buffers[Mask]};
            int count=2;
            if (first) {
                count=3;
            }
            for (int i=0;i<count;++i) {
                VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
                b.image=images[i];
                b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
                b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                b.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                b.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
                VkBufferImageCopy copy{};
                copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                copy.imageExtent={w,h,1};
                vkCmdCopyBufferToImage(cmd,inputs[i],images[i],b.newLayout,1,&copy);
                b.oldLayout=b.newLayout;
                b.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                b.srcAccessMask=b.dstAccessMask;
                b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,compute,0,0,nullptr,0,nullptr,1,&b);
            }
            first=false;
            barrier(true);
        }
        if (timingMode) {
            vkCmdResetQueryPool(cmd,queries,0,3);
        } else if (phase==1) {
            vkCmdResetQueryPool(cmd,queries,0,3);
        }
        auto mark=[&](unsigned index) {
            if (!timingMode && phase!=1) {
                return;
            }
            vkCmdWriteTimestamp(cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,queries,index);
        };
        mark(0);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,1,&set,0,nullptr);
        float t=float(phase)/factor;
        float time[]={t,float(net->previousPair),0,0};
        if (net->linear) {
            time[0]=.5f;
        }
        auto dispatch=[&](int kernel,const Args& args,int x,int y,int z) {
            if (!x) {
                return;
            }
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,kernels[kernel]);
            vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,80,&args);
            vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,80,16,time);
            vkCmdDispatch(cmd,x,y,z);
            barrier(false,kernel==8);
        };
        if (hud && phase==1) {
            for (int k:{6,7}) {
                dispatch(k,net->render,(w+7)/8,(h+7)/8,1);
            }
        }
        size_t start=0;
        if (phase!=1) {
            if (net->linear) {
                start=net->plan.size();
            } else {
                start=net->phaseStart;
            }
        }
        for (size_t i=start;i<net->plan.size();++i) {
            if (phase==1 && int(i)==net->phaseStart) {
                mark(1);
            }
            const auto& step=net->step(i);
            dispatch(step.shader,step.constants,step.x,step.y,step.z);
        }
        if (phase==1 && net->phaseStart==int(net->plan.size())) {
            mark(1);
        }
        time[0]=t;
        time[2]=float(net->linear);
        dispatch(8,net->render,(w+7)/8,(h+7)/8,1);
        if (phase==1) {
            mark(2);
        } else {
            mark(1);
        }
        if (timingMode) {
            pendingPhase=phase;
        } else {
            pending=phase==1;
        }
        return buffers[Output];
    }
};
}
