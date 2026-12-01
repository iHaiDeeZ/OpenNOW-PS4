// SPDX-License-Identifier: GPL-3.0-or-later
// PS4 screen drawn by the GPU (see ps4_gpu_presenter.hpp): ps4-kit's statically linked RADV, its
// VK_EXT_headless_surface + VK_KHR_swapchain on VideoOut (ps4-kit gpu/ps4_vk_wsi.cpp), and three
// small shaders (ps4/shaders). On the PS4 a GPU address is the CPU address, so the decoder's output
// pictures, the uploaded ones and the interface canvas all live in one CPU-cached ("onion") memory
// pool that the shaders read through texel buffer views; nothing is copied for the GPU.
#include "ps4_gpu_presenter.hpp"
#ifdef OPENNOW_PS4
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include "ps4_vk_wsi.h"
#include "video_geometry.hpp"
#include "../app_storage.h"
#include "ps4_present_vert.h"
#include "ps4_video_frag.h"
#include "ps4_ui_frag.h"
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <utility>

extern "C" {
void opennow_media_note(const char*);
unsigned long long sceKernelGetProcessTime();
int sceKernelIsNeoMode();
const char* sceKernelGetFsSandboxRandomWord();
int sceKernelLoadStartModule(const char*,std::size_t,const void*,std::uint32_t,void*,int*);
int sceKernelDlsym(int,const char*,void**);
}

namespace opennow::ps4gpu {
namespace {
constexpr std::size_t MiB=std::size_t(1)<<20;
constexpr std::size_t poolAlign=2*MiB;
// Videodec2's six output pictures (Ps4VideoDecoder::slots): 1080p NV12 needs ~3 MiB each.
constexpr std::size_t decoderBytes=24*MiB;
constexpr std::size_t uploadBytes=uploadSlots*uploadSlotBytes;
constexpr std::size_t canvasBytes=std::size_t(screenWidth)*screenHeight*4;
constexpr std::size_t poolBytes=poolAlign+decoderBytes+uploadBytes+canvasBytes;

void note(const char* format,...) __attribute__((format(printf,1,2)));
void note(const char* format,...) {
 char line[300];va_list args;va_start(args,format);std::vsnprintf(line,sizeof(line),format,args);va_end(args);
 opennow_media_note(line);
}

// Every Vulkan entry point used, loaded once and checked by name.
#define INSTANCE_FNS(X) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceProperties) \
 X(vkGetPhysicalDeviceMemoryProperties) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceFormatProperties) \
 X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkCreateHeadlessSurfaceEXT) \
 X(vkGetPhysicalDeviceSurfaceFormatsKHR)
#define DEVICE_FNS(X) X(vkGetDeviceQueue) X(vkCreateSwapchainKHR) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) \
 X(vkQueuePresentKHR) X(vkCreateImageView) X(vkCreateRenderPass) X(vkCreateFramebuffer) X(vkCreateCommandPool) \
 X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkResetCommandBuffer) \
 X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) \
 X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw) X(vkCmdPipelineBarrier) X(vkCmdWriteTimestamp) \
 X(vkCmdResetQueryPool) X(vkQueueSubmit) X(vkCreateFence) X(vkWaitForFences) X(vkResetFences) \
 X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreatePipelineLayout) X(vkCreateGraphicsPipelines) \
 X(vkCreateDescriptorSetLayout) X(vkCreateDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
 X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkAllocateMemory) X(vkBindBufferMemory) X(vkMapMemory) \
 X(vkCreateBufferView) X(vkCreateQueryPool) X(vkGetQueryPoolResults)
#define DECLARE(fn) PFN_##fn p_##fn=nullptr;
INSTANCE_FNS(DECLARE)
DEVICE_FNS(DECLARE)
#undef DECLARE

// The video shader's push constants (ps4/shaders/video.frag, std430 offsets).
struct VideoPush {
 float origin[2],step[2];
 std::int32_t size[2],luma,lumaPitch,chroma,chromaPitch,chromaV,format,fullRange,bt601;
};
static_assert(sizeof(VideoPush)==56);
constexpr std::uint32_t pushBytes=64;

struct State {
 VkInstance instance=VK_NULL_HANDLE;VkPhysicalDevice physical=VK_NULL_HANDLE;VkDevice device=VK_NULL_HANDLE;
 VkQueue queue=VK_NULL_HANDLE;std::uint32_t family=0;
 VkSurfaceKHR surface=VK_NULL_HANDLE;VkSwapchainKHR swapchain=VK_NULL_HANDLE;
 static constexpr VkFormat format=VK_FORMAT_R8G8B8A8_UNORM;   // VideoOut A8B8G8R8 sRGB, as the CPU path
 VkRenderPass pass=VK_NULL_HANDLE;
 static constexpr std::uint32_t maxImages=4;
 VkImage images[maxImages]{};VkImageView views[maxImages]{};VkFramebuffer framebuffers[maxImages]{};std::uint32_t imageCount=0;
 VkDeviceMemory memory=VK_NULL_HANDLE;VkBuffer buffer=VK_NULL_HANDLE;
 VkBufferView bytes=VK_NULL_HANDLE,pairs=VK_NULL_HANDLE,pixels=VK_NULL_HANDLE;
 std::uint8_t* mapped=nullptr;std::size_t decoderAt=0,uploadAt=0,canvasAt=0;
 VkDescriptorSetLayout setLayout=VK_NULL_HANDLE;VkDescriptorPool descriptors=VK_NULL_HANDLE;VkDescriptorSet set=VK_NULL_HANDLE;
 VkPipelineLayout layout=VK_NULL_HANDLE;VkPipeline videoPipeline=VK_NULL_HANDLE,screenPipeline=VK_NULL_HANDLE,overlayPipeline=VK_NULL_HANDLE;
 VkCommandPool commands=VK_NULL_HANDLE;VkCommandBuffer cmd=VK_NULL_HANDLE;VkFence fence=VK_NULL_HANDLE;
 VkQueryPool queries=VK_NULL_HANDLE;double timestampNs=0;std::uint64_t timestampMask=~0ull;
 std::uint32_t image=0;bool acquired=false,inFlight=false,timed=false,video=false;
 Layer layer=Layer::screen;Video picture{};
};
State s;
bool poolReady=false;               // the pool (and canvas) exists: never freed while the app runs
std::atomic_bool running{false},statistics{true};
std::atomic_bool attempted{false};  // start() ran (successfully or not)
char statusLine[120]="CPU \xC2\xB7 GPU drawing not started";
std::atomic<std::uint64_t> frameCount{0},cpuUs{0},cpuMaxUs{0},gpuFrames{0},gpuUs{0},gpuMaxUs{0},videoFrames{0};

void setStatus(const char* format,...) __attribute__((format(printf,1,2)));
void setStatus(const char* format,...) {
 va_list args;va_start(args,format);std::vsnprintf(statusLine,sizeof(statusLine),format,args);va_end(args);
}
void raiseMax(std::atomic<std::uint64_t>& max,std::uint64_t value) noexcept {
 for(auto seen=max.load();value>seen&&!max.compare_exchange_weak(seen,value);){}
}
// The kit's swapchain log, into media.log.
void kitLog(const char* line) {note("GPU %s",line);}

// A failing step: the CPU draws from here on (demo_renderer.cpp).
bool fail(const char* step,VkResult result) {
 note("GPU %s failed: %d; the CPU draws the screen from now on",step,static_cast<int>(result));
 setStatus("CPU \xC2\xB7 GPU %s failed (%d)",step,static_cast<int>(result));
 running=false;
 return false;
}
#define CHECK(step,call) do{const VkResult r_=(call);if(r_!=VK_SUCCESS)return fail(step,r_);}while(0)

std::uint32_t memoryType(std::uint32_t allowed,VkMemoryPropertyFlags wanted) {
 VkPhysicalDeviceMemoryProperties properties{};p_vkGetPhysicalDeviceMemoryProperties(s.physical,&properties);
 for(std::uint32_t i=0;i<properties.memoryTypeCount;++i)
  if((allowed&(1u<<i))&&(properties.memoryTypes[i].propertyFlags&wanted)==wanted)return i;
 return UINT32_MAX;
}

bool createDevice() {
 auto gipa=ps4kit::vk_get_instance_proc_addr_fn();
 auto createInstance=reinterpret_cast<PFN_vkCreateInstance>(gipa(VK_NULL_HANDLE,"vkCreateInstance"));
 if(!createInstance)return fail("vkCreateInstance lookup",VK_ERROR_INITIALIZATION_FAILED);
 const char* instanceExtensions[]={VK_KHR_SURFACE_EXTENSION_NAME,VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME};
 VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};app.pApplicationName="OpenNOW PS4";app.apiVersion=VK_API_VERSION_1_1;
 VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};ici.pApplicationInfo=&app;
 ici.enabledExtensionCount=2;ici.ppEnabledExtensionNames=instanceExtensions;
 CHECK("vkCreateInstance",createInstance(&ici,nullptr,&s.instance));
#define LOAD(fn) p_##fn=reinterpret_cast<PFN_##fn>(gipa(s.instance,#fn));if(!p_##fn)return fail(#fn " lookup",VK_ERROR_INITIALIZATION_FAILED);
 INSTANCE_FNS(LOAD)
#undef LOAD
 std::uint32_t count=1;
 const VkResult listed=p_vkEnumeratePhysicalDevices(s.instance,&count,&s.physical);
 if((listed!=VK_SUCCESS&&listed!=VK_INCOMPLETE)||!count)return fail("vkEnumeratePhysicalDevices",listed);
 VkPhysicalDeviceProperties properties{};p_vkGetPhysicalDeviceProperties(s.physical,&properties);
 std::uint32_t families=0;p_vkGetPhysicalDeviceQueueFamilyProperties(s.physical,&families,nullptr);
 VkQueueFamilyProperties family[8]{};families=families>8?8:families;p_vkGetPhysicalDeviceQueueFamilyProperties(s.physical,&families,family);
 bool found=false;
 for(std::uint32_t i=0;i<families&&!found;++i)if(family[i].queueFlags&VK_QUEUE_GRAPHICS_BIT){s.family=i;found=true;}
 if(!found)return fail("graphics queue",VK_ERROR_INITIALIZATION_FAILED);
 // The three texel buffer formats the shaders read.
 for(VkFormat format:{VK_FORMAT_R8_UNORM,VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8G8B8A8_UNORM}) {
  VkFormatProperties support{};p_vkGetPhysicalDeviceFormatProperties(s.physical,format,&support);
  if(!(support.bufferFeatures&VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT))return fail("texel buffer format",VK_ERROR_FORMAT_NOT_SUPPORTED);
 }
 const std::uint32_t validBits=family[s.family].timestampValidBits;
 if(properties.limits.timestampComputeAndGraphics&&validBits&&std::isfinite(properties.limits.timestampPeriod)&&properties.limits.timestampPeriod>0) {
  s.timestampNs=properties.limits.timestampPeriod;s.timestampMask=validBits>=64?~0ull:((1ull<<validBits)-1);
 }
 note("GPU device %s, Vulkan %u.%u.%u, timestamps %.3f ns (%u bits)",properties.deviceName,VK_API_VERSION_MAJOR(properties.apiVersion),
  VK_API_VERSION_MINOR(properties.apiVersion),VK_API_VERSION_PATCH(properties.apiVersion),s.timestampNs,validBits);
 const float priority=1.0f;
 VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};qci.queueFamilyIndex=s.family;qci.queueCount=1;qci.pQueuePriorities=&priority;
 const char* deviceExtensions[]={VK_KHR_SWAPCHAIN_EXTENSION_NAME};
 VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};dci.queueCreateInfoCount=1;dci.pQueueCreateInfos=&qci;
 dci.enabledExtensionCount=1;dci.ppEnabledExtensionNames=deviceExtensions;
 CHECK("vkCreateDevice",p_vkCreateDevice(s.physical,&dci,nullptr,&s.device));
 auto gdpa=p_vkGetDeviceProcAddr;
#define LOAD(fn) p_##fn=reinterpret_cast<PFN_##fn>(gdpa(s.device,#fn));if(!p_##fn)return fail(#fn " lookup",VK_ERROR_INITIALIZATION_FAILED);
 DEVICE_FNS(LOAD)
#undef LOAD
 p_vkGetDeviceQueue(s.device,s.family,0,&s.queue);
 return s.queue!=VK_NULL_HANDLE||fail("vkGetDeviceQueue",VK_ERROR_INITIALIZATION_FAILED);
}

// One CPU-cached, GPU-coherent pool: decoder pictures, uploaded pictures, the canvas. Each region is
// 2 MiB aligned from the pool's own (2 MiB aligned) start.
bool createPool() {
 VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};bci.size=poolBytes;bci.usage=VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT;
 CHECK("vkCreateBuffer",p_vkCreateBuffer(s.device,&bci,nullptr,&s.buffer));
 VkMemoryRequirements requirements{};p_vkGetBufferMemoryRequirements(s.device,s.buffer,&requirements);
 VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};mai.allocationSize=requirements.size;
 mai.memoryTypeIndex=memoryType(requirements.memoryTypeBits,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_CACHED_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
 if(mai.memoryTypeIndex==UINT32_MAX)return fail("cached memory type",VK_ERROR_OUT_OF_DEVICE_MEMORY);
 CHECK("vkAllocateMemory",p_vkAllocateMemory(s.device,&mai,nullptr,&s.memory));
 CHECK("vkBindBufferMemory",p_vkBindBufferMemory(s.device,s.buffer,s.memory,0));
 void* at=nullptr;
 CHECK("vkMapMemory",p_vkMapMemory(s.device,s.memory,0,VK_WHOLE_SIZE,0,&at));
 s.mapped=static_cast<std::uint8_t*>(at);
 const auto address=reinterpret_cast<std::uintptr_t>(s.mapped);
 s.decoderAt=((address+poolAlign-1)&~std::uintptr_t(poolAlign-1))-address;
 s.uploadAt=s.decoderAt+decoderBytes;s.canvasAt=s.uploadAt+uploadBytes;
 for(auto [view,format]:{std::pair{&s.bytes,VK_FORMAT_R8_UNORM},std::pair{&s.pairs,VK_FORMAT_R8G8_UNORM},std::pair{&s.pixels,VK_FORMAT_R8G8B8A8_UNORM}}) {
  VkBufferViewCreateInfo vci{VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO};vci.buffer=s.buffer;vci.format=format;vci.offset=0;vci.range=VK_WHOLE_SIZE;
  CHECK("vkCreateBufferView",p_vkCreateBufferView(s.device,&vci,nullptr,view));
 }
 poolReady=true;
 note("GPU pool %zu MiB at %p (type %u): decoder +%zu, upload +%zu, canvas +%zu",static_cast<std::size_t>(requirements.size/MiB),at,
  mai.memoryTypeIndex,s.decoderAt,s.uploadAt,s.canvasAt);
 return true;
}

bool createPipelines() {
 VkDescriptorSetLayoutBinding bindings[3]{};
 for(std::uint32_t i=0;i<3;++i)bindings[i]={i,VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
 VkDescriptorSetLayoutCreateInfo lci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};lci.bindingCount=3;lci.pBindings=bindings;
 CHECK("vkCreateDescriptorSetLayout",p_vkCreateDescriptorSetLayout(s.device,&lci,nullptr,&s.setLayout));
 VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER,3};
 VkDescriptorPoolCreateInfo pci{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};pci.maxSets=1;pci.poolSizeCount=1;pci.pPoolSizes=&size;
 CHECK("vkCreateDescriptorPool",p_vkCreateDescriptorPool(s.device,&pci,nullptr,&s.descriptors));
 VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};dai.descriptorPool=s.descriptors;dai.descriptorSetCount=1;dai.pSetLayouts=&s.setLayout;
 CHECK("vkAllocateDescriptorSets",p_vkAllocateDescriptorSets(s.device,&dai,&s.set));
 const VkBufferView views[3]={s.bytes,s.pairs,s.pixels};
 VkWriteDescriptorSet writes[3]{};
 for(std::uint32_t i=0;i<3;++i){writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};writes[i].dstSet=s.set;writes[i].dstBinding=i;writes[i].descriptorCount=1;
  writes[i].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER;writes[i].pTexelBufferView=&views[i];}
 p_vkUpdateDescriptorSets(s.device,3,writes,0,nullptr);
 VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT,0,pushBytes};
 VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};plci.setLayoutCount=1;plci.pSetLayouts=&s.setLayout;
 plci.pushConstantRangeCount=1;plci.pPushConstantRanges=&range;
 CHECK("vkCreatePipelineLayout",p_vkCreatePipelineLayout(s.device,&plci,nullptr,&s.layout));

 VkAttachmentDescription color{};color.format=State::format;color.samples=VK_SAMPLE_COUNT_1_BIT;
 color.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
 color.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;color.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
 color.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;color.finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
 VkAttachmentReference reference{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
 VkSubpassDescription subpass{};subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;subpass.colorAttachmentCount=1;subpass.pColorAttachments=&reference;
 VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};rpi.attachmentCount=1;rpi.pAttachments=&color;rpi.subpassCount=1;rpi.pSubpasses=&subpass;
 CHECK("vkCreateRenderPass",p_vkCreateRenderPass(s.device,&rpi,nullptr,&s.pass));

 auto module=[&](const std::uint32_t* code,std::size_t bytes,VkShaderModule& out){
  VkShaderModuleCreateInfo mci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};mci.codeSize=bytes;mci.pCode=code;
  return p_vkCreateShaderModule(s.device,&mci,nullptr,&out);
 };
 VkShaderModule vertex=VK_NULL_HANDLE,videoFragment=VK_NULL_HANDLE,uiFragment=VK_NULL_HANDLE;
 CHECK("vertex shader",module(ps4_present_vert,sizeof(ps4_present_vert),vertex));
 CHECK("video shader",module(ps4_video_frag,sizeof(ps4_video_frag),videoFragment));
 CHECK("ui shader",module(ps4_ui_frag,sizeof(ps4_ui_frag),uiFragment));

 VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
 VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
 VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};viewport.viewportCount=1;viewport.scissorCount=1;
 VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};raster.cullMode=VK_CULL_MODE_NONE;raster.lineWidth=1.0f;
 VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};multisample.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
 VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
 const VkDynamicState dynamic[]={VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
 VkPipelineDynamicStateCreateInfo dynamics{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};dynamics.dynamicStateCount=2;dynamics.pDynamicStates=dynamic;
 const auto pipeline=[&](VkShaderModule fragment,bool blend,VkPipeline& out){
  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,vertex,"main",nullptr};
  stages[1]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,fragment,"main",nullptr};
  VkPipelineColorBlendAttachmentState attachment{};attachment.colorWriteMask=0xf;
  if(blend) {
   // Premultiplied "over": the canvas colour plus what its alpha leaves of the video.
   attachment.blendEnable=VK_TRUE;
   attachment.srcColorBlendFactor=attachment.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
   attachment.dstColorBlendFactor=attachment.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
   attachment.colorBlendOp=attachment.alphaBlendOp=VK_BLEND_OP_ADD;
  }
  VkPipelineColorBlendStateCreateInfo blending{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};blending.attachmentCount=1;blending.pAttachments=&attachment;
  VkGraphicsPipelineCreateInfo gpi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  gpi.stageCount=2;gpi.pStages=stages;gpi.pVertexInputState=&vertexInput;gpi.pInputAssemblyState=&assembly;gpi.pViewportState=&viewport;
  gpi.pRasterizationState=&raster;gpi.pMultisampleState=&multisample;gpi.pDepthStencilState=&depth;gpi.pColorBlendState=&blending;
  gpi.pDynamicState=&dynamics;gpi.layout=s.layout;gpi.renderPass=s.pass;
  return p_vkCreateGraphicsPipelines(s.device,VK_NULL_HANDLE,1,&gpi,nullptr,&out);
 };
 const auto compileStart=sceKernelGetProcessTime();
 CHECK("video pipeline",pipeline(videoFragment,false,s.videoPipeline));
 CHECK("screen pipeline",pipeline(uiFragment,false,s.screenPipeline));
 CHECK("overlay pipeline",pipeline(uiFragment,true,s.overlayPipeline));
 note("GPU pipelines compiled in %llu ms",static_cast<unsigned long long>((sceKernelGetProcessTime()-compileStart)/1000));
 p_vkDestroyShaderModule(s.device,vertex,nullptr);p_vkDestroyShaderModule(s.device,videoFragment,nullptr);p_vkDestroyShaderModule(s.device,uiFragment,nullptr);

 VkCommandPoolCreateInfo cpi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};cpi.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;cpi.queueFamilyIndex=s.family;
 CHECK("vkCreateCommandPool",p_vkCreateCommandPool(s.device,&cpi,nullptr,&s.commands));
 VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};cai.commandPool=s.commands;cai.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;cai.commandBufferCount=1;
 CHECK("vkAllocateCommandBuffers",p_vkAllocateCommandBuffers(s.device,&cai,&s.cmd));
 VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
 CHECK("vkCreateFence",p_vkCreateFence(s.device,&fci,nullptr,&s.fence));
 if(s.timestampNs>0) {
  VkQueryPoolCreateInfo qpi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};qpi.queryType=VK_QUERY_TYPE_TIMESTAMP;qpi.queryCount=2;
  if(p_vkCreateQueryPool(s.device,&qpi,nullptr,&s.queries)!=VK_SUCCESS){s.queries=VK_NULL_HANDLE;s.timestampNs=0;}
 }
 return true;
}

// Last, so a failure before it leaves VideoOut untouched for the CPU path.
bool createSwapchain() {
 VkHeadlessSurfaceCreateInfoEXT hci{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
 CHECK("vkCreateHeadlessSurfaceEXT",p_vkCreateHeadlessSurfaceEXT(s.instance,&hci,nullptr,&s.surface));
 std::uint32_t formats=0;p_vkGetPhysicalDeviceSurfaceFormatsKHR(s.physical,s.surface,&formats,nullptr);
 VkSurfaceFormatKHR offered[8]{};formats=formats>8?8:formats;p_vkGetPhysicalDeviceSurfaceFormatsKHR(s.physical,s.surface,&formats,offered);
 bool rgba=false;for(std::uint32_t i=0;i<formats;++i)rgba=rgba||offered[i].format==State::format;
 if(!rgba)return fail("R8G8B8A8 swapchain format",VK_ERROR_FORMAT_NOT_SUPPORTED);
 VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
 sci.surface=s.surface;sci.minImageCount=2;sci.imageFormat=State::format;sci.imageColorSpace=VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
 sci.imageExtent={screenWidth,screenHeight};sci.imageArrayLayers=1;sci.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
 sci.preTransform=VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;sci.compositeAlpha=VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
 sci.presentMode=VK_PRESENT_MODE_FIFO_KHR;sci.clipped=VK_TRUE;
 CHECK("vkCreateSwapchainKHR",p_vkCreateSwapchainKHR(s.device,&sci,nullptr,&s.swapchain));
 s.imageCount=0;p_vkGetSwapchainImagesKHR(s.device,s.swapchain,&s.imageCount,nullptr);
 if(!s.imageCount||s.imageCount>State::maxImages)return fail("swapchain images",VK_ERROR_INITIALIZATION_FAILED);
 CHECK("vkGetSwapchainImagesKHR",p_vkGetSwapchainImagesKHR(s.device,s.swapchain,&s.imageCount,s.images));
 for(std::uint32_t i=0;i<s.imageCount;++i) {
  VkImageViewCreateInfo vci{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};vci.image=s.images[i];vci.viewType=VK_IMAGE_VIEW_TYPE_2D;vci.format=State::format;
  vci.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
  CHECK("vkCreateImageView",p_vkCreateImageView(s.device,&vci,nullptr,&s.views[i]));
  VkFramebufferCreateInfo fci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};fci.renderPass=s.pass;fci.attachmentCount=1;fci.pAttachments=&s.views[i];
  fci.width=screenWidth;fci.height=screenHeight;fci.layers=1;
  CHECK("vkCreateFramebuffer",p_vkCreateFramebuffer(s.device,&fci,nullptr,&s.framebuffers[i]));
 }
 return true;
}

void readTimestamps() {
 if(!s.timed)return;
 s.timed=false;
 std::uint64_t ticks[2]{};
 if(p_vkGetQueryPoolResults(s.device,s.queries,0,2,sizeof(ticks),ticks,sizeof(ticks[0]),VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS)return;
 const std::uint64_t spent=(ticks[1]-ticks[0])&s.timestampMask;
 const auto us=static_cast<std::uint64_t>(double(spent)*s.timestampNs/1000.0);
 if(us>1000000)return;   // a wrapped or bogus pair
 ++gpuFrames;gpuUs+=us;raiseMax(gpuMaxUs,us);
}
}

bool wanted() noexcept {
 if(FILE* f=std::fopen(opennow_storage_file("gpu-present.off"),"rb")){std::fclose(f);return false;}
 return true;
}
void setWanted(bool on) noexcept {
 const char* marker=opennow_storage_file("gpu-present.off");
 if(!on){if(FILE* f=std::fopen(marker,"wb"))std::fclose(f);}
 else std::remove(marker);
}
void setStatistics(bool on) noexcept {
 statistics=on;
 if(!on)ps4kit::set_step_trace(0);
}
bool statisticsOn() noexcept {return statistics.load();}

bool start() noexcept {
 if(running.load())return true;
 if(s.device!=VK_NULL_HANDLE)return false;   // one attempt per run
 attempted=true;
 if(!wanted()){setStatus("CPU \xC2\xB7 GPU drawing is off in Settings");note("GPU presenter off (Settings)");return false;}
 // NEO mode hands the app the Pro's own GPU, which the kit's RADV doesn't describe (it knows Liverpool).
 if(sceKernelIsNeoMode()==1){setStatus("CPU \xC2\xB7 PS4 Pro in NEO mode");note("GPU presenter off: NEO mode");return false;}
 ps4kit::set_log(kitLog);
 ps4kit::set_stats_log(false);
 ps4kit::set_step_trace(statistics.load()?300:0);
 const auto begin=sceKernelGetProcessTime();
 const bool made=createDevice()&&createPool()&&createPipelines()&&createSwapchain();
 // RADV loaded libSceGnmDriver with the device and may have used the GPU: from here on closing the app
 // needs sceGnmSubmitDone, also while the screen is idle (no flips) or the CPU draws it.
 if(s.device!=VK_NULL_HANDLE)gnmDriver();
 if(!made)return false;
 running=true;
 setStatus("GPU \xC2\xB7 Vulkan (RADV)");
 note("GPU presenter ready in %llu ms: %u swapchain images",static_cast<unsigned long long>((sceKernelGetProcessTime()-begin)/1000),s.imageCount);
 return true;
}
bool active() noexcept {return running.load();}
void stop() noexcept {
 // Bounded: after a GPU stop an unbounded wait would freeze the CPU path that takes over.
 if(s.inFlight&&p_vkWaitForFences)p_vkWaitForFences(s.device,1,&s.fence,VK_TRUE,2000000000ull);
 s.inFlight=s.acquired=false;running=false;
}
// The kit opens VideoOut when the swapchain is made (even one that then fails).
int videoHandle() noexcept {return s.surface!=VK_NULL_HANDLE?ps4kit::video_handle():-1;}
const char* status() noexcept {return statusLine;}

std::uint32_t* canvas() noexcept {return poolReady?reinterpret_cast<std::uint32_t*>(s.mapped+s.canvasAt):nullptr;}
void setLayer(Layer layer) noexcept {s.layer=layer;}
Pool decoderPool() noexcept {return poolReady?Pool{s.mapped+s.decoderAt,decoderBytes}:Pool{};}
Pool uploadPool() noexcept {return poolReady?Pool{s.mapped+s.uploadAt,uploadBytes}:Pool{};}
bool sampleable(const void* plane) noexcept {
 const auto* at=static_cast<const std::uint8_t*>(plane);
 return poolReady&&at>=s.mapped+s.decoderAt&&at<s.mapped+s.canvasAt;
}
void setVideo(const Video& picture) noexcept {
 s.picture=picture;
 s.video=picture.format!=Video::Format::none&&picture.width&&picture.height&&sampleable(picture.luma)&&sampleable(picture.chroma)&&
         (picture.format!=Video::Format::i420||sampleable(picture.chromaV));
}

bool acquire() noexcept {
 if(!running.load())return false;
 if(s.acquired)return true;
 const VkResult r=p_vkAcquireNextImageKHR(s.device,s.swapchain,UINT64_MAX,VK_NULL_HANDLE,VK_NULL_HANDLE,&s.image);
 if(r!=VK_SUCCESS&&r!=VK_SUBOPTIMAL_KHR)return fail("vkAcquireNextImageKHR",r);
 if(s.image>=s.imageCount)return fail("swapchain image index",VK_ERROR_OUT_OF_DATE_KHR);
 s.acquired=true;
 return true;
}
void waitIdle() noexcept {
 if(!s.inFlight)return;
 // Two seconds: a frame takes ~1 ms; longer means the GPU stopped.
 const VkResult r=p_vkWaitForFences(s.device,1,&s.fence,VK_TRUE,2000000000ull);
 if(r!=VK_SUCCESS){fail("vkWaitForFences",r);return;}
 s.inFlight=false;
 readTimestamps();
}
bool present() noexcept {
 if(!running.load()||!s.acquired)return false;
 const auto begin=sceKernelGetProcessTime();
 waitIdle();
 if(!running.load())return false;
 CHECK("vkResetCommandBuffer",p_vkResetCommandBuffer(s.cmd,0));
 VkCommandBufferBeginInfo cbi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};cbi.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
 CHECK("vkBeginCommandBuffer",p_vkBeginCommandBuffer(s.cmd,&cbi));
 const bool timed=s.queries!=VK_NULL_HANDLE&&statistics.load();
 if(timed){p_vkCmdResetQueryPool(s.cmd,s.queries,0,2);p_vkCmdWriteTimestamp(s.cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,s.queries,0);}
 // The CPU wrote the canvas, Videodec2 the pictures: make both visible to the shaders.
 VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
 barrier.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_MEMORY_WRITE_BIT;barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
 p_vkCmdPipelineBarrier(s.cmd,VK_PIPELINE_STAGE_HOST_BIT|VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
 VkClearValue clear{};clear.color.float32[3]=1.0f;
 VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};rbi.renderPass=s.pass;rbi.framebuffer=s.framebuffers[s.image];
 rbi.renderArea={{0,0},{screenWidth,screenHeight}};rbi.clearValueCount=1;rbi.pClearValues=&clear;
 p_vkCmdBeginRenderPass(s.cmd,&rbi,VK_SUBPASS_CONTENTS_INLINE);
 p_vkCmdBindDescriptorSets(s.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s.layout,0,1,&s.set,0,nullptr);
 const bool drawVideo=s.layer!=Layer::screen&&s.video;
 if(drawVideo) {
  const auto& v=s.picture;
  const auto rect=video::fitVideoRect(v.width,v.height,screenWidth,screenHeight);
  const VkViewport viewport{float(rect.x),float(rect.y),float(rect.width),float(rect.height),0.0f,1.0f};
  const VkRect2D scissor{{static_cast<std::int32_t>(rect.x),static_cast<std::int32_t>(rect.y)},{rect.width,rect.height}};
  VideoPush push{};
  push.origin[0]=float(rect.x);push.origin[1]=float(rect.y);
  push.step[0]=float(v.width)/float(rect.width);push.step[1]=float(v.height)/float(rect.height);
  push.size[0]=static_cast<std::int32_t>(v.width);push.size[1]=static_cast<std::int32_t>(v.height);
  push.luma=static_cast<std::int32_t>(v.luma-s.mapped);push.lumaPitch=static_cast<std::int32_t>(v.lumaPitch);
  if(v.format==Video::Format::nv12) {
   push.chroma=static_cast<std::int32_t>((v.chroma-s.mapped)/2);push.chromaPitch=static_cast<std::int32_t>(v.chromaPitch/2);push.format=0;
  } else {
   push.chroma=static_cast<std::int32_t>(v.chroma-s.mapped);push.chromaV=static_cast<std::int32_t>(v.chromaV-s.mapped);
   push.chromaPitch=static_cast<std::int32_t>(v.chromaPitch);push.format=1;
  }
  push.fullRange=v.fullRange;push.bt601=v.bt601;
  p_vkCmdBindPipeline(s.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s.videoPipeline);
  p_vkCmdSetViewport(s.cmd,0,1,&viewport);p_vkCmdSetScissor(s.cmd,0,1,&scissor);
  p_vkCmdPushConstants(s.cmd,s.layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(push),&push);
  p_vkCmdDraw(s.cmd,3,1,0,0);
 }
 if(s.layer!=Layer::none) {
  const VkViewport viewport{0.0f,0.0f,float(screenWidth),float(screenHeight),0.0f,1.0f};
  const VkRect2D scissor{{0,0},{screenWidth,screenHeight}};
  const std::int32_t base=static_cast<std::int32_t>(s.canvasAt/4);
  p_vkCmdBindPipeline(s.cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s.layer==Layer::overlay?s.overlayPipeline:s.screenPipeline);
  p_vkCmdSetViewport(s.cmd,0,1,&viewport);p_vkCmdSetScissor(s.cmd,0,1,&scissor);
  p_vkCmdPushConstants(s.cmd,s.layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(base),&base);
  p_vkCmdDraw(s.cmd,3,1,0,0);
 }
 p_vkCmdEndRenderPass(s.cmd);
 if(timed)p_vkCmdWriteTimestamp(s.cmd,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,s.queries,1);
 CHECK("vkEndCommandBuffer",p_vkEndCommandBuffer(s.cmd));
 CHECK("vkResetFences",p_vkResetFences(s.device,1,&s.fence));
 VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};si.commandBufferCount=1;si.pCommandBuffers=&s.cmd;
 CHECK("vkQueueSubmit",p_vkQueueSubmit(s.queue,1,&si,s.fence));
 s.inFlight=true;s.timed=timed;s.acquired=false;
 // The flip is queued behind the frame's GPU work (ac_ps4_submit_flip): no CPU wait.
 VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};pi.swapchainCount=1;pi.pSwapchains=&s.swapchain;pi.pImageIndices=&s.image;
 const VkResult presented=p_vkQueuePresentKHR(s.queue,&pi);
 if(presented!=VK_SUCCESS&&presented!=VK_SUBOPTIMAL_KHR)return fail("vkQueuePresentKHR",presented);
 const auto spent=sceKernelGetProcessTime()-begin;
 ++frameCount;cpuUs+=spent;raiseMax(cpuMaxUs,spent);if(drawVideo)++videoFrames;
 return true;
}

void resetMaxima() noexcept {cpuMaxUs=0;gpuMaxUs=0;}

namespace {
std::atomic<int(*)()> gnmSubmitDone{nullptr};
std::atomic<unsigned long long> lastSubmitDone{0};
}
int gnmDriver() noexcept {
 // libSceVdecCore calls into libSceGnmDriver, which an app that never draws with GNM does not load:
 // the first call ends the app (0xa0020101). After the kit's RADV has loaded it (GPU presenter),
 // loading it again returns the same module.
 static const int module=[]{
  char path[128];const char* word=sceKernelGetFsSandboxRandomWord();
  // A Pro running the app in NEO mode uses the NEO build of the driver.
  if(sceKernelIsNeoMode()==1) {
   std::snprintf(path,sizeof(path),"/%s/common/lib/libSceGnmDriverForNeoMode.sprx",word?word:"system");
   const int neo=sceKernelLoadStartModule(path,0,nullptr,0,nullptr,nullptr);
   if(neo>=0)return neo;
  }
  std::snprintf(path,sizeof(path),"/%s/common/lib/libSceGnmDriver.sprx",word?word:"system");
  return sceKernelLoadStartModule(path,0,nullptr,0,nullptr,nullptr);
 }();
 static const bool attached=[]{
  void* fn=nullptr;
  if(module<0||sceKernelDlsym(module,"sceGnmSubmitDone",&fn)!=0||!fn) {
   note("GPU sceGnmSubmitDone not found (module %x): closing the app may end it as a crash",static_cast<unsigned>(module));
   return false;
  }
  gnmSubmitDone.store(reinterpret_cast<int(*)()>(fn));
  note("GPU sceGnmSubmitDone ready: the screen loops call it (the system suspends the app there)");
  return true;
 }();
 (void)attached;
 return module;
}
void submitDone() noexcept {
 const auto fn=gnmSubmitDone.load(std::memory_order_relaxed);
 if(!fn)return;
 // At most every 4 ms (as the kit's RADV between flips): a suspend waits for the next one.
 const auto now=sceKernelGetProcessTime();
 if(now-lastSubmitDone.load(std::memory_order_relaxed)<4000)return;
 lastSubmitDone.store(now,std::memory_order_relaxed);
 fn();
}
}
namespace opennow {
// A PS4 Pro running the app in NEO mode: its CPU cores run at 2.13 GHz (a launch PS4's at 1.6 GHz).
bool ps4NeoMode() noexcept {
 static const bool neo=sceKernelIsNeoMode()==1;
 return neo;
}
// Software 1080p60 is offered while the GPU draws the screen (stream_settings.hpp). Before
// demo::run starts the presenter (settings load early): whether it will try.
bool ps4GpuPresentation() noexcept {
 if(ps4gpu::active())return true;
 if(ps4gpu::attempted.load())return false;   // it didn't start, or stopped after a failure
 static const bool expected=ps4gpu::wanted()&&sceKernelIsNeoMode()!=1;
 return expected;
}
}
namespace opennow::ps4gpu {
Stats stats() noexcept {
 Stats out;
 out.frames=frameCount.load();out.cpuUs=cpuUs.load();out.cpuMaxUs=cpuMaxUs.load();
 out.gpuFrames=gpuFrames.load();out.gpuUs=gpuUs.load();out.gpuMaxUs=gpuMaxUs.load();out.videoFrames=videoFrames.load();
 return out;
}
}
#endif
