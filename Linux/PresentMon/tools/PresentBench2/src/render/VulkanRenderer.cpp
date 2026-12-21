// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/render/VulkanRenderer.h>
#include <PresentBench2/scene/CubeScene.h>
#include <PresentBench2/scene/CubeShadersSpirv.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <stdexcept>
#include <vector>

namespace pmon::lin::pb2 {
VkCompositeAlphaFlagBitsKHR SelectCompositeAlpha(VkCompositeAlphaFlagsKHR supportedModes)
{
	constexpr std::array kPreferenceOrder{
		VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
		VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
		VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
		VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
	};
	for (const auto mode : kPreferenceOrder) {
		if ((supportedModes & mode) != 0) {
			return mode;
		}
	}
	throw std::runtime_error(
		std::format("surface reported no recognized composite-alpha mode (supportedCompositeAlpha=0x{:x})",
					(uint32_t)supportedModes));
}

namespace {
/// Fixed seed so the cube layout is the same on every run of a given configuration.
constexpr uint32_t kCubePlacementSeed = 0x5EEDu;

void VkCheck(VkResult result, const char* what)
{
	if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
		throw std::runtime_error(std::format("{} failed: {}", what, (int)result));
	}
}

[[nodiscard]] VkPresentModeKHR ToVkPresentMode(VkPresentMode mode)
{
	switch (mode) {
	case VkPresentMode::ImmediateKhr:
		return VK_PRESENT_MODE_IMMEDIATE_KHR;
	case VkPresentMode::MailboxKhr:
		return VK_PRESENT_MODE_MAILBOX_KHR;
	case VkPresentMode::FifoKhr:
		return VK_PRESENT_MODE_FIFO_KHR;
	case VkPresentMode::FifoRelaxedKhr:
		return VK_PRESENT_MODE_FIFO_RELAXED_KHR;
	}
	return VK_PRESENT_MODE_IMMEDIATE_KHR;
}

class VulkanRenderer final : public IRenderBackend
{
public:
	VulkanRenderer(IBenchWindow& window, const BenchConfig& config)
		: window_(window)
		, config_(config)
	{
		try {
			const VkExtent2D extent = window_.GetExtent();
			width_ = extent.width;
			height_ = extent.height;
			CreateInstance_();
			surface_ = window_.CreateSurface(instance_);
			SelectPhysicalDevice_();
			CreateDevice_();
			CreateSceneResources_();
			CreateFrameSlots_();
			CreateSwapchain_();
		} catch (...) {
			Cleanup_();
			throw;
		}
	}

	~VulkanRenderer() override { Cleanup_(); }

	void WaitForFrameSlot() override
	{
		auto& slot = slots_[slotIndex_];
		VkCheck(vkWaitForFences(device_, 1, &slot.inFlightFence, VK_TRUE, UINT64_MAX), "vkWaitForFences");
		VkCheck(vkResetFences(device_, 1, &slot.inFlightFence), "vkResetFences");
	}

	void Render(const FrameInfo& info) override
	{
		auto& slot = slots_[slotIndex_];
		uint32_t imageIndex = 0;
		VkResult acq = VK_SUCCESS;
		for (int attempt = 0; attempt < 3; ++attempt) {
			acq = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, slot.imageAvailable, VK_NULL_HANDLE,
										&imageIndex);
			if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
				RecreateSwapchain_();
				continue;
			}
			break;
		}
		VkCheck(acq, "vkAcquireNextImageKHR");
		pendingImageIndex_ = imageIndex;

		UpdateUniforms_(info, slot);

		// Cube draws are split into contiguous ranges, one per submission; the first submission also runs the clears.
		const uint32_t draws = config_.workload.drawCalls;
		const uint32_t submissions = config_.workload.submissions;
		for (uint32_t s = 0; s < submissions; ++s) {
			const VkCommandBuffer cmd = slot.cmds[s];
			VkCheck(vkResetCommandBuffer(cmd, 0), "vkResetCommandBuffer");
			VkCommandBufferBeginInfo bi{};
			bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
			VkCheck(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");
			const uint32_t first = s * (draws / submissions) + std::min(s, draws % submissions);
			const uint32_t count = draws / submissions + (s < draws % submissions ? 1u : 0u);
			if (s == 0) {
				RecordClearPasses_(cmd, slot, info, imageIndex, first, count);
			} else {
				RecordLoadPass_(cmd, slot, info, imageIndex, first, count);
			}
			VkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

			// Submission order alone does not order memory between submissions, so each one waits on the previous
			// submission's semaphore. Only the first waits for the swapchain image, and only the last signals the
			// present semaphore and the frame fence.
			const bool last = s + 1 == submissions;
			VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
			if (s > 0) {
				waitStage |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
			}
			VkSubmitInfo si{};
			si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
			si.waitSemaphoreCount = 1;
			si.pWaitSemaphores = s == 0 ? &slot.imageAvailable : &slot.chain[s - 1];
			si.pWaitDstStageMask = &waitStage;
			si.commandBufferCount = 1;
			si.pCommandBuffers = &cmd;
			si.signalSemaphoreCount = 1;
			si.pSignalSemaphores = last ? &renderFinished_[pendingImageIndex_] : &slot.chain[s];
			VkCheck(vkQueueSubmit(queue_, 1, &si, last ? slot.inFlightFence : VK_NULL_HANDLE), "vkQueueSubmit");
		}
	}

	PresentResult Present(const FrameInfo&) override
	{
		VkPresentInfoKHR pi{};
		pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
		pi.waitSemaphoreCount = 1;
		pi.pWaitSemaphores = &renderFinished_[pendingImageIndex_];
		pi.swapchainCount = 1;
		pi.pSwapchains = &swapchain_;
		pi.pImageIndices = &pendingImageIndex_;
		const VkResult pr = vkQueuePresentKHR(queue_, &pi);
		if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) {
			RecreateSwapchain_();
			slotIndex_ = (slotIndex_ + 1) % slots_.size();
			return {.framesPresented = pr == VK_SUBOPTIMAL_KHR ? 1u : 0u};
		} else {
			VkCheck(pr, "vkQueuePresentKHR");
		}
		slotIndex_ = (slotIndex_ + 1) % slots_.size();
		return {};
	}

	VkPresentMode GetPresentMode() const override { return presentMode_; }
private:
	struct FrameSlot
	{
		/// One command buffer per queue submission of the frame.
		std::vector<VkCommandBuffer> cmds;
		VkSemaphore imageAvailable = VK_NULL_HANDLE;
		/// Semaphores chaining consecutive submissions of the frame (submissions - 1 of them).
		std::vector<VkSemaphore> chain;
		VkFence inFlightFence = VK_NULL_HANDLE;
		VkBuffer uniformBuffer = VK_NULL_HANDLE;
		VkDeviceMemory uniformMemory = VK_NULL_HANDLE;
		VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
		VkImage depthImage = VK_NULL_HANDLE;
		VkDeviceMemory depthMemory = VK_NULL_HANDLE;
		VkImageView depthView = VK_NULL_HANDLE;
	};

	void Cleanup_()
	{
		if (device_) {
			const VkResult waitResult = vkDeviceWaitIdle(device_);
			if (waitResult != VK_SUCCESS) {
				spdlog::error("vkDeviceWaitIdle during renderer cleanup failed: {}", (int)waitResult);
			}
		}
		DestroySwapchainDependent_();
		DestroyFrameSlots_();
		DestroySceneResources_();
		if (cmdPool_) {
			vkDestroyCommandPool(device_, cmdPool_, nullptr);
			cmdPool_ = VK_NULL_HANDLE;
		}
		if (device_) {
			vkDestroyDevice(device_, nullptr);
			device_ = VK_NULL_HANDLE;
		}
		if (surface_) {
			vkDestroySurfaceKHR(instance_, surface_, nullptr);
			surface_ = VK_NULL_HANDLE;
		}
		if (instance_) {
			vkDestroyInstance(instance_, nullptr);
			instance_ = VK_NULL_HANDLE;
		}
	}

	void CreateInstance_()
	{
		VkApplicationInfo appInfo{};
		appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName = "presentbench2";
		appInfo.apiVersion = VK_API_VERSION_1_1;

		std::vector<const char*> extensions = window_.RequiredInstanceExtensions();
		VkInstanceCreateInfo ici{};
		ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		ici.pApplicationInfo = &appInfo;
		ici.enabledExtensionCount = (uint32_t)extensions.size();
		ici.ppEnabledExtensionNames = extensions.data();
		const char* validationLayer = "VK_LAYER_KHRONOS_validation";
		if (config_.enableValidationLayer) {
			ici.enabledLayerCount = 1;
			ici.ppEnabledLayerNames = &validationLayer;
		}
		VkCheck(vkCreateInstance(&ici, nullptr, &instance_), "vkCreateInstance");
	}

	void SelectPhysicalDevice_()
	{
		uint32_t physCount = 0;
		VkCheck(vkEnumeratePhysicalDevices(instance_, &physCount, nullptr), "vkEnumeratePhysicalDevices(count)");
		if (physCount == 0) {
			throw std::runtime_error("No Vulkan physical devices");
		}
		std::vector<VkPhysicalDevice> phys(physCount);
		VkCheck(vkEnumeratePhysicalDevices(instance_, &physCount, phys.data()), "vkEnumeratePhysicalDevices");

		auto tryPick = [&](uint32_t index) -> bool {
			if (index >= physCount) {
				return false;
			}
			VkPhysicalDevice device = phys[index];
			uint32_t queueCount = 0;
			vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, nullptr);
			std::vector<VkQueueFamilyProperties> queues(queueCount);
			vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, queues.data());
			for (uint32_t i = 0; i < queueCount; ++i) {
				VkBool32 presentSupport = VK_FALSE;
				VkCheck(vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface_, &presentSupport),
						"vkGetPhysicalDeviceSurfaceSupportKHR");
				if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presentSupport) {
					physical_ = device;
					graphicsFamily_ = i;
					VkPhysicalDeviceProperties props{};
					vkGetPhysicalDeviceProperties(device, &props);
					spdlog::info("Using Vulkan device {}: {}", index, props.deviceName);
					return true;
				}
			}
			return false;
		};

		if (config_.deviceIndex) {
			if (!tryPick(*config_.deviceIndex)) {
				throw std::runtime_error(std::format("Vulkan device index {} not presentable", *config_.deviceIndex));
			}
			return;
		}

		for (uint32_t i = 0; i < physCount; ++i) {
			VkPhysicalDeviceProperties props{};
			vkGetPhysicalDeviceProperties(phys[i], &props);
			if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) {
				continue;
			}
			if (tryPick(i)) {
				return;
			}
		}
		for (uint32_t i = 0; i < physCount; ++i) {
			if (tryPick(i)) {
				return;
			}
		}
		throw std::runtime_error("No graphics+present Vulkan queue family");
	}

	void CreateDevice_()
	{
		float priority = 1.f;
		VkDeviceQueueCreateInfo qci{};
		qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
		qci.queueFamilyIndex = graphicsFamily_;
		qci.queueCount = 1;
		qci.pQueuePriorities = &priority;
		const std::array<const char*, 1> deviceExts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
		VkDeviceCreateInfo dci{};
		dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
		dci.queueCreateInfoCount = 1;
		dci.pQueueCreateInfos = &qci;
		dci.enabledExtensionCount = 1;
		dci.ppEnabledExtensionNames = deviceExts.data();
		VkCheck(vkCreateDevice(physical_, &dci, nullptr, &device_), "vkCreateDevice");
		vkGetDeviceQueue(device_, graphicsFamily_, 0, &queue_);

		VkCommandPoolCreateInfo cpci{};
		cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
		cpci.queueFamilyIndex = graphicsFamily_;
		cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		VkCheck(vkCreateCommandPool(device_, &cpci, nullptr, &cmdPool_), "vkCreateCommandPool");
	}

	[[nodiscard]] uint32_t FindMemoryType_(uint32_t typeBits, VkMemoryPropertyFlags props) const
	{
		VkPhysicalDeviceMemoryProperties memProps{};
		vkGetPhysicalDeviceMemoryProperties(physical_, &memProps);
		for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
			if ((typeBits & (1u << i)) && (memProps.memoryTypes[i].propertyFlags & props) == props) {
				return i;
			}
		}
		throw std::runtime_error("FindMemoryType failed");
	}

	void CreateBuffer_(VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags memProps, VkBuffer& buffer,
					   VkDeviceMemory& memory)
	{
		VkBufferCreateInfo bci{};
		bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
		bci.size = size;
		bci.usage = usage;
		bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		VkCheck(vkCreateBuffer(device_, &bci, nullptr, &buffer), "vkCreateBuffer");
		VkMemoryRequirements req{};
		vkGetBufferMemoryRequirements(device_, buffer, &req);
		VkMemoryAllocateInfo ai{};
		ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		ai.allocationSize = req.size;
		ai.memoryTypeIndex = FindMemoryType_(req.memoryTypeBits, memProps);
		VkCheck(vkAllocateMemory(device_, &ai, nullptr, &memory), "vkAllocateMemory");
		VkCheck(vkBindBufferMemory(device_, buffer, memory, 0), "vkBindBufferMemory");
	}

	void CreateSceneResources_()
	{
		VkShaderModuleCreateInfo vci{};
		vci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
		vci.codeSize = shaders::kSpirvVertCount * sizeof(uint32_t);
		vci.pCode = shaders::kSpirvVert;
		VkCheck(vkCreateShaderModule(device_, &vci, nullptr, &vertModule_), "vkCreateShaderModule(vert)");
		VkShaderModuleCreateInfo fci = vci;
		fci.codeSize = shaders::kSpirvFragCount * sizeof(uint32_t);
		fci.pCode = shaders::kSpirvFrag;
		VkCheck(vkCreateShaderModule(device_, &fci, nullptr, &fragModule_), "vkCreateShaderModule(frag)");

		VkDescriptorSetLayoutBinding binding{};
		binding.binding = 0;
		binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		binding.descriptorCount = 1;
		binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
		VkDescriptorSetLayoutCreateInfo dlci{};
		dlci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
		dlci.bindingCount = 1;
		dlci.pBindings = &binding;
		VkCheck(vkCreateDescriptorSetLayout(device_, &dlci, nullptr, &setLayout_), "vkCreateDescriptorSetLayout");

		VkPushConstantRange push{};
		push.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
		push.offset = 0;
		push.size = sizeof(uint32_t);
		VkPipelineLayoutCreateInfo plci{};
		plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
		plci.setLayoutCount = 1;
		plci.pSetLayouts = &setLayout_;
		plci.pushConstantRangeCount = 1;
		plci.pPushConstantRanges = &push;
		VkCheck(vkCreatePipelineLayout(device_, &plci, nullptr, &pipelineLayout_), "vkCreatePipelineLayout");

		const auto& verts = CubeVertices();
		const VkDeviceSize vertBytes = sizeof(CubeVertex) * verts.size();
		CreateBuffer_(vertBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
					  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, vertexBuffer_,
					  vertexMemory_);
		void* mapped = nullptr;
		VkCheck(vkMapMemory(device_, vertexMemory_, 0, vertBytes, 0, &mapped), "vkMapMemory(vertex)");
		std::memcpy(mapped, verts.data(), (size_t)vertBytes);
		vkUnmapMemory(device_, vertexMemory_);

		const auto& indices = CubeIndices();
		const VkDeviceSize indexBytes = sizeof(uint16_t) * indices.size();
		CreateBuffer_(indexBytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
					  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, indexBuffer_,
					  indexMemory_);
		VkCheck(vkMapMemory(device_, indexMemory_, 0, indexBytes, 0, &mapped), "vkMapMemory(index)");
		std::memcpy(mapped, indices.data(), (size_t)indexBytes);
		vkUnmapMemory(device_, indexMemory_);
	}

	void CreateFrameSlots_()
	{
		const uint32_t submissions = config_.workload.submissions;
		VkPhysicalDeviceProperties props{};
		vkGetPhysicalDeviceProperties(physical_, &props);
		const VkDeviceSize alignment = std::max<VkDeviceSize>(props.limits.minUniformBufferOffsetAlignment, 1);
		uniformStride_ = ((VkDeviceSize)sizeof(FrameConstants) + alignment - 1) / alignment * alignment;
		spdlog::info("Workload: {} cube draw calls in {} submissions per frame", config_.workload.drawCalls,
					 submissions);

		slots_.resize(config_.framesInFlight);
		VkDescriptorPoolSize poolSize{};
		poolSize.type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
		poolSize.descriptorCount = (uint32_t)slots_.size();
		VkDescriptorPoolCreateInfo dpci{};
		dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
		dpci.maxSets = (uint32_t)slots_.size();
		dpci.poolSizeCount = 1;
		dpci.pPoolSizes = &poolSize;
		VkCheck(vkCreateDescriptorPool(device_, &dpci, nullptr, &descriptorPool_), "vkCreateDescriptorPool");

		for (auto& slot : slots_) {
			VkCommandBufferAllocateInfo cai{};
			cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
			cai.commandPool = cmdPool_;
			cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
			cai.commandBufferCount = submissions;
			slot.cmds.resize(submissions);
			VkCheck(vkAllocateCommandBuffers(device_, &cai, slot.cmds.data()), "vkAllocateCommandBuffers");
			VkSemaphoreCreateInfo sei{};
			sei.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			VkCheck(vkCreateSemaphore(device_, &sei, nullptr, &slot.imageAvailable), "vkCreateSemaphore");
			slot.chain.resize(submissions - 1);
			for (VkSemaphore& link : slot.chain) {
				VkCheck(vkCreateSemaphore(device_, &sei, nullptr, &link), "vkCreateSemaphore(chain)");
			}
			VkFenceCreateInfo fi{};
			fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
			fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
			VkCheck(vkCreateFence(device_, &fi, nullptr, &slot.inFlightFence), "vkCreateFence");

			CreateBuffer_(uniformStride_ * config_.workload.drawCalls, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
						  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
						  slot.uniformBuffer, slot.uniformMemory);

			VkDescriptorSetAllocateInfo dsai{};
			dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			dsai.descriptorPool = descriptorPool_;
			dsai.descriptorSetCount = 1;
			dsai.pSetLayouts = &setLayout_;
			VkCheck(vkAllocateDescriptorSets(device_, &dsai, &slot.descriptorSet), "vkAllocateDescriptorSets");
			VkDescriptorBufferInfo dbi{};
			dbi.buffer = slot.uniformBuffer;
			dbi.range = sizeof(FrameConstants);
			VkWriteDescriptorSet write{};
			write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
			write.dstSet = slot.descriptorSet;
			write.dstBinding = 0;
			write.descriptorCount = 1;
			write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
			write.pBufferInfo = &dbi;
			vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
		}
	}

	/// Writes one FrameConstants block per cube, each at its dynamic-offset stride.
	void UpdateUniforms_(const FrameInfo& info, FrameSlot& slot)
	{
		const CameraMatrices camera = BuildCamera(extent_.width, extent_.height, true);
		const uint32_t draws = config_.workload.drawCalls;
		void* mapped = nullptr;
		VkCheck(vkMapMemory(device_, slot.uniformMemory, 0, uniformStride_ * draws, 0, &mapped),
				"vkMapMemory(uniform)");
		char* bytes = static_cast<char*>(mapped);
		for (uint32_t i = 0; i < draws; ++i) {
			const FrameConstants constants = BuildCubeConstants(info.sceneTimeSec, camera, cubePlacements_[i]);
			std::memcpy(bytes + uniformStride_ * i, &constants, sizeof(constants));
		}
		vkUnmapMemory(device_, slot.uniformMemory);
	}

	/// First submission of a frame: runs the clear passes; the last one also draws this submission's cubes.
	void RecordClearPasses_(const VkCommandBuffer cmd, const FrameSlot& slot, const FrameInfo& info,
							const uint32_t imageIndex, const uint32_t first, const uint32_t count)
	{
		std::array<VkClearValue, 2> clears{};
		clears[0].color.float32[0] = kClearR;
		clears[0].color.float32[1] = kClearG;
		clears[0].color.float32[2] = kClearB;
		clears[0].color.float32[3] = 1.f;
		clears[1].depthStencil.depth = 1.f;
		for (uint32_t i = 0; i < info.clears; ++i) {
			VkRenderPassBeginInfo rpbi{};
			rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
			rpbi.renderPass = renderPass_;
			rpbi.framebuffer = framebuffers_[slotIndex_ * images_.size() + imageIndex];
			rpbi.renderArea.extent = extent_;
			rpbi.clearValueCount = 2;
			rpbi.pClearValues = clears.data();
			vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
			if (i + 1 == info.clears) {
				DrawCubes_(cmd, slot, first, count, info.gpuLoad);
			}
			vkCmdEndRenderPass(cmd);
		}
	}

	/// Later submissions of a frame: load the previous submission's color and depth, then draw their cubes.
	void RecordLoadPass_(const VkCommandBuffer cmd, const FrameSlot& slot, const FrameInfo& info,
						 const uint32_t imageIndex, const uint32_t first, const uint32_t count)
	{
		VkRenderPassBeginInfo rpbi{};
		rpbi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
		rpbi.renderPass = renderPassLoad_;
		rpbi.framebuffer = framebuffers_[slotIndex_ * images_.size() + imageIndex];
		rpbi.renderArea.extent = extent_;
		vkCmdBeginRenderPass(cmd, &rpbi, VK_SUBPASS_CONTENTS_INLINE);
		DrawCubes_(cmd, slot, first, count, info.gpuLoad);
		vkCmdEndRenderPass(cmd);
	}

	/// Binds the cube pipeline state and draws cubes [first, first + count), each with its own uniform block.
	void DrawCubes_(const VkCommandBuffer cmd, const FrameSlot& slot, const uint32_t first, const uint32_t count,
					const uint32_t gpuLoad)
	{
		vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
		VkViewport vp{};
		vp.width = (float)extent_.width;
		vp.height = (float)extent_.height;
		vp.maxDepth = 1.f;
		vkCmdSetViewport(cmd, 0, 1, &vp);
		VkRect2D scissor{};
		scissor.extent = extent_;
		vkCmdSetScissor(cmd, 0, 1, &scissor);
		vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(uint32_t), &gpuLoad);
		VkDeviceSize offset = 0;
		vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer_, &offset);
		vkCmdBindIndexBuffer(cmd, indexBuffer_, 0, VK_INDEX_TYPE_UINT16);
		for (uint32_t i = first; i < first + count; ++i) {
			const auto dynamicOffset = (uint32_t)(uniformStride_ * i);
			vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &slot.descriptorSet, 1,
									&dynamicOffset);
			vkCmdDrawIndexed(cmd, kCubeIndexCount, 1, 0, 0, 0);
		}
	}

	void CreateSwapchain_()
	{
		VkSurfaceCapabilitiesKHR caps{};
		VkCheck(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps),
				"vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
		extent_ = caps.currentExtent;
		if (extent_.width == UINT32_MAX) {
			extent_.width = std::clamp(width_, caps.minImageExtent.width, caps.maxImageExtent.width);
			extent_.height = std::clamp(height_, caps.minImageExtent.height, caps.maxImageExtent.height);
		}
		if (extent_.width == 0 || extent_.height == 0) {
			throw std::runtime_error("surface returned a zero-sized extent for the fixed-size window");
		}
		width_ = extent_.width;
		height_ = extent_.height;
		cubePlacements_ = BuildCubePlacements(config_.workload.drawCalls, (float)extent_.width / (float)extent_.height,
											  kCubePlacementSeed);

		uint32_t imageCount = std::max(config_.swap.bufferCount, caps.minImageCount);
		if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) {
			imageCount = caps.maxImageCount;
		}
		spdlog::info("Swapchain minImageCount request={} clamped={}", config_.swap.bufferCount, imageCount);

		uint32_t formatCount = 0;
		VkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &formatCount, nullptr),
				"vkGetPhysicalDeviceSurfaceFormatsKHR(count)");
		if (formatCount == 0) {
			throw std::runtime_error("surface reported no Vulkan formats");
		}
		std::vector<VkSurfaceFormatKHR> formats(formatCount);
		VkCheck(vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &formatCount, formats.data()),
				"vkGetPhysicalDeviceSurfaceFormatsKHR");
		VkSurfaceFormatKHR chosen = formats[0];
		for (const auto& f : formats) {
			if (f.format == VK_FORMAT_B8G8R8A8_UNORM && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
				chosen = f;
				break;
			}
		}
		swapFormat_ = chosen.format;

		uint32_t modeCount = 0;
		VkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modeCount, nullptr),
				"vkGetPhysicalDeviceSurfacePresentModesKHR(count)");
		std::vector<VkPresentModeKHR> modes(modeCount);
		VkCheck(vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modeCount, modes.data()),
				"vkGetPhysicalDeviceSurfacePresentModesKHR");
		VkPresentModeKHR desired = ToVkPresentMode(config_.swap.vkMode);
		VkPresentMode effectiveMode = config_.swap.vkMode;
		if (std::find(modes.begin(), modes.end(), desired) == modes.end()) {
			desired = VK_PRESENT_MODE_FIFO_KHR;
			effectiveMode = VkPresentMode::FifoKhr;
			spdlog::warn("Requested present mode unavailable; falling back to FIFO");
		}

		VkSwapchainCreateInfoKHR ci{};
		ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
		ci.surface = surface_;
		ci.minImageCount = imageCount;
		ci.imageFormat = swapFormat_;
		ci.imageColorSpace = chosen.colorSpace;
		ci.imageExtent = extent_;
		ci.imageArrayLayers = 1;
		ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
		ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
		ci.preTransform = caps.currentTransform;
		ci.compositeAlpha = SelectCompositeAlpha(caps.supportedCompositeAlpha);
		ci.presentMode = desired;
		ci.clipped = VK_TRUE;
		VkCheck(vkCreateSwapchainKHR(device_, &ci, nullptr, &swapchain_), "vkCreateSwapchainKHR");
		presentMode_ = effectiveMode;

		uint32_t actualCount = 0;
		VkCheck(vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, nullptr), "vkGetSwapchainImagesKHR(count)");
		if (actualCount == 0) {
			throw std::runtime_error("swapchain returned no images");
		}
		images_.resize(actualCount);
		VkCheck(vkGetSwapchainImagesKHR(device_, swapchain_, &actualCount, images_.data()), "vkGetSwapchainImagesKHR");
		CreateSwapchainDependent_();
	}

	void RecreateSwapchain_()
	{
		spdlog::info("Recreating Vulkan swapchain");
		VkCheck(vkDeviceWaitIdle(device_), "vkDeviceWaitIdle(recreate)");
		DestroySwapchainDependent_();
		CreateSwapchain_();
	}

	void CreateSwapchainDependent_()
	{
		CreateRenderPass_();
		for (auto& slot : slots_) {
			CreateDepthImage_(slot);
		}
		imageViews_.resize(images_.size());
		framebuffers_.resize(images_.size() * slots_.size());
		renderFinished_.resize(images_.size());
		for (size_t i = 0; i < images_.size(); ++i) {
			VkImageViewCreateInfo vci{};
			vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
			vci.image = images_[i];
			vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
			vci.format = swapFormat_;
			vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
			vci.subresourceRange.levelCount = 1;
			vci.subresourceRange.layerCount = 1;
			VkCheck(vkCreateImageView(device_, &vci, nullptr, &imageViews_[i]), "vkCreateImageView");
			for (size_t slotIndex = 0; slotIndex < slots_.size(); ++slotIndex) {
				const std::array<VkImageView, 2> attachments = {imageViews_[i], slots_[slotIndex].depthView};
				VkFramebufferCreateInfo fbci{};
				fbci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
				fbci.renderPass = renderPass_;
				fbci.attachmentCount = 2;
				fbci.pAttachments = attachments.data();
				fbci.width = extent_.width;
				fbci.height = extent_.height;
				fbci.layers = 1;
				VkCheck(vkCreateFramebuffer(device_, &fbci, nullptr, &framebuffers_[slotIndex * images_.size() + i]),
						"vkCreateFramebuffer");
			}
			VkSemaphoreCreateInfo sei{};
			sei.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
			VkCheck(vkCreateSemaphore(device_, &sei, nullptr, &renderFinished_[i]), "vkCreateSemaphore");
		}
		CreatePipeline_();
	}

	void CreateRenderPass_()
	{
		renderPass_ = BuildRenderPass_(false);
		renderPassLoad_ = BuildRenderPass_(true);
	}

	/// Color and depth pass. `loadContents` keeps what earlier submissions of the frame drew instead of clearing.
	/// Depth is kept past the pass whenever a later submission of the frame will read it.
	VkRenderPass BuildRenderPass_(const bool loadContents)
	{
		const bool depthKept = loadContents || config_.workload.submissions > 1;
		VkAttachmentDescription color{};
		color.format = swapFormat_;
		color.samples = VK_SAMPLE_COUNT_1_BIT;
		color.loadOp = loadContents ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
		color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		color.initialLayout = loadContents ? VK_IMAGE_LAYOUT_PRESENT_SRC_KHR : VK_IMAGE_LAYOUT_UNDEFINED;
		color.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

		VkAttachmentDescription depth{};
		depth.format = depthFormat_;
		depth.samples = VK_SAMPLE_COUNT_1_BIT;
		depth.loadOp = loadContents ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_CLEAR;
		depth.storeOp = depthKept ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
		depth.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
		depth.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
		depth.initialLayout =
			loadContents ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
		depth.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkAttachmentReference colorRef{};
		colorRef.attachment = 0;
		colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
		VkAttachmentReference depthRef{};
		depthRef.attachment = 1;
		depthRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

		VkSubpassDescription subpass{};
		subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
		subpass.colorAttachmentCount = 1;
		subpass.pColorAttachments = &colorRef;
		subpass.pDepthStencilAttachment = &depthRef;

		VkSubpassDependency dep{};
		dep.srcSubpass = VK_SUBPASS_EXTERNAL;
		dep.dstSubpass = 0;
		dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
						   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
		dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
						   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
		dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

		const std::array<VkAttachmentDescription, 2> attachments = {color, depth};
		VkRenderPassCreateInfo rpci{};
		rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
		rpci.attachmentCount = 2;
		rpci.pAttachments = attachments.data();
		rpci.subpassCount = 1;
		rpci.pSubpasses = &subpass;
		rpci.dependencyCount = 1;
		rpci.pDependencies = &dep;
		VkRenderPass pass = VK_NULL_HANDLE;
		VkCheck(vkCreateRenderPass(device_, &rpci, nullptr, &pass), "vkCreateRenderPass");
		return pass;
	}

	void CreateDepthImage_(FrameSlot& slot)
	{
		VkImageCreateInfo ici{};
		ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		ici.imageType = VK_IMAGE_TYPE_2D;
		ici.format = depthFormat_;
		ici.extent = {extent_.width, extent_.height, 1};
		ici.mipLevels = 1;
		ici.arrayLayers = 1;
		ici.samples = VK_SAMPLE_COUNT_1_BIT;
		ici.tiling = VK_IMAGE_TILING_OPTIMAL;
		ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
		ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		VkCheck(vkCreateImage(device_, &ici, nullptr, &slot.depthImage), "vkCreateImage(depth)");
		VkMemoryRequirements req{};
		vkGetImageMemoryRequirements(device_, slot.depthImage, &req);
		VkMemoryAllocateInfo ai{};
		ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		ai.allocationSize = req.size;
		ai.memoryTypeIndex = FindMemoryType_(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
		VkCheck(vkAllocateMemory(device_, &ai, nullptr, &slot.depthMemory), "vkAllocateMemory(depth)");
		VkCheck(vkBindImageMemory(device_, slot.depthImage, slot.depthMemory, 0), "vkBindImageMemory(depth)");

		VkImageViewCreateInfo vci{};
		vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
		vci.image = slot.depthImage;
		vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
		vci.format = depthFormat_;
		vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
		vci.subresourceRange.levelCount = 1;
		vci.subresourceRange.layerCount = 1;
		VkCheck(vkCreateImageView(device_, &vci, nullptr, &slot.depthView), "vkCreateImageView(depth)");
	}

	void CreatePipeline_()
	{
		std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
		stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
		stages[0].module = vertModule_;
		stages[0].pName = "main";
		stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
		stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
		stages[1].module = fragModule_;
		stages[1].pName = "main";

		VkVertexInputBindingDescription binding{};
		binding.binding = 0;
		binding.stride = sizeof(CubeVertex);
		binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
		std::array<VkVertexInputAttributeDescription, 2> attrs{};
		attrs[0].location = 0;
		attrs[0].binding = 0;
		attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[0].offset = offsetof(CubeVertex, position);
		attrs[1].location = 1;
		attrs[1].binding = 0;
		attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
		attrs[1].offset = offsetof(CubeVertex, normal);
		VkPipelineVertexInputStateCreateInfo vi{};
		vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
		vi.vertexBindingDescriptionCount = 1;
		vi.pVertexBindingDescriptions = &binding;
		vi.vertexAttributeDescriptionCount = 2;
		vi.pVertexAttributeDescriptions = attrs.data();

		VkPipelineInputAssemblyStateCreateInfo ia{};
		ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
		ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

		VkPipelineViewportStateCreateInfo vp{};
		vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
		vp.viewportCount = 1;
		vp.scissorCount = 1;

		VkPipelineRasterizationStateCreateInfo rs{};
		rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
		rs.cullMode = VK_CULL_MODE_BACK_BIT;
		rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
		rs.lineWidth = 1.f;

		VkPipelineMultisampleStateCreateInfo ms{};
		ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
		ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

		VkPipelineDepthStencilStateCreateInfo ds{};
		ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
		ds.depthTestEnable = VK_TRUE;
		ds.depthWriteEnable = VK_TRUE;
		ds.depthCompareOp = VK_COMPARE_OP_LESS;

		VkPipelineColorBlendAttachmentState blendAtt{};
		blendAtt.colorWriteMask =
			VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
		VkPipelineColorBlendStateCreateInfo blend{};
		blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
		blend.attachmentCount = 1;
		blend.pAttachments = &blendAtt;

		const std::array<VkDynamicState, 2> dynStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
		VkPipelineDynamicStateCreateInfo dyn{};
		dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
		dyn.dynamicStateCount = 2;
		dyn.pDynamicStates = dynStates.data();

		VkGraphicsPipelineCreateInfo pci{};
		pci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
		pci.stageCount = 2;
		pci.pStages = stages.data();
		pci.pVertexInputState = &vi;
		pci.pInputAssemblyState = &ia;
		pci.pViewportState = &vp;
		pci.pRasterizationState = &rs;
		pci.pMultisampleState = &ms;
		pci.pDepthStencilState = &ds;
		pci.pColorBlendState = &blend;
		pci.pDynamicState = &dyn;
		pci.layout = pipelineLayout_;
		pci.renderPass = renderPass_;
		VkCheck(vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &pci, nullptr, &pipeline_),
				"vkCreateGraphicsPipelines");
	}

	void DestroyFrameSlots_()
	{
		for (auto& slot : slots_) {
			if (slot.imageAvailable) {
				vkDestroySemaphore(device_, slot.imageAvailable, nullptr);
			}
			for (VkSemaphore link : slot.chain) {
				vkDestroySemaphore(device_, link, nullptr);
			}
			if (slot.inFlightFence) {
				vkDestroyFence(device_, slot.inFlightFence, nullptr);
			}
			if (slot.uniformBuffer) {
				vkDestroyBuffer(device_, slot.uniformBuffer, nullptr);
			}
			if (slot.uniformMemory) {
				vkFreeMemory(device_, slot.uniformMemory, nullptr);
			}
		}
		slots_.clear();
		if (descriptorPool_) {
			vkDestroyDescriptorPool(device_, descriptorPool_, nullptr);
			descriptorPool_ = VK_NULL_HANDLE;
		}
	}

	void DestroySceneResources_()
	{
		if (pipelineLayout_) {
			vkDestroyPipelineLayout(device_, pipelineLayout_, nullptr);
			pipelineLayout_ = VK_NULL_HANDLE;
		}
		if (setLayout_) {
			vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
			setLayout_ = VK_NULL_HANDLE;
		}
		if (indexBuffer_) {
			vkDestroyBuffer(device_, indexBuffer_, nullptr);
			indexBuffer_ = VK_NULL_HANDLE;
		}
		if (indexMemory_) {
			vkFreeMemory(device_, indexMemory_, nullptr);
			indexMemory_ = VK_NULL_HANDLE;
		}
		if (vertexBuffer_) {
			vkDestroyBuffer(device_, vertexBuffer_, nullptr);
			vertexBuffer_ = VK_NULL_HANDLE;
		}
		if (vertexMemory_) {
			vkFreeMemory(device_, vertexMemory_, nullptr);
			vertexMemory_ = VK_NULL_HANDLE;
		}
		if (fragModule_) {
			vkDestroyShaderModule(device_, fragModule_, nullptr);
			fragModule_ = VK_NULL_HANDLE;
		}
		if (vertModule_) {
			vkDestroyShaderModule(device_, vertModule_, nullptr);
			vertModule_ = VK_NULL_HANDLE;
		}
	}

	void DestroySwapchainDependent_()
	{
		if (pipeline_) {
			vkDestroyPipeline(device_, pipeline_, nullptr);
			pipeline_ = VK_NULL_HANDLE;
		}
		for (auto sem : renderFinished_) {
			if (sem) {
				vkDestroySemaphore(device_, sem, nullptr);
			}
		}
		renderFinished_.clear();
		for (auto fb : framebuffers_) {
			if (fb) {
				vkDestroyFramebuffer(device_, fb, nullptr);
			}
		}
		framebuffers_.clear();
		for (auto view : imageViews_) {
			if (view) {
				vkDestroyImageView(device_, view, nullptr);
			}
		}
		imageViews_.clear();
		for (auto& slot : slots_) {
			if (slot.depthView) {
				vkDestroyImageView(device_, slot.depthView, nullptr);
				slot.depthView = VK_NULL_HANDLE;
			}
			if (slot.depthImage) {
				vkDestroyImage(device_, slot.depthImage, nullptr);
				slot.depthImage = VK_NULL_HANDLE;
			}
			if (slot.depthMemory) {
				vkFreeMemory(device_, slot.depthMemory, nullptr);
				slot.depthMemory = VK_NULL_HANDLE;
			}
		}
		if (renderPass_) {
			vkDestroyRenderPass(device_, renderPass_, nullptr);
			renderPass_ = VK_NULL_HANDLE;
		}
		if (renderPassLoad_) {
			vkDestroyRenderPass(device_, renderPassLoad_, nullptr);
			renderPassLoad_ = VK_NULL_HANDLE;
		}
		if (swapchain_) {
			vkDestroySwapchainKHR(device_, swapchain_, nullptr);
			swapchain_ = VK_NULL_HANDLE;
		}
		images_.clear();
	}

	IBenchWindow& window_;
	BenchConfig config_{};
	uint32_t width_ = 0;
	uint32_t height_ = 0;
	VkInstance instance_ = VK_NULL_HANDLE;
	VkSurfaceKHR surface_ = VK_NULL_HANDLE;
	VkPhysicalDevice physical_ = VK_NULL_HANDLE;
	VkDevice device_ = VK_NULL_HANDLE;
	VkQueue queue_ = VK_NULL_HANDLE;
	uint32_t graphicsFamily_ = 0;
	VkCommandPool cmdPool_ = VK_NULL_HANDLE;
	VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
	VkFormat swapFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
	VkFormat depthFormat_ = VK_FORMAT_D32_SFLOAT;
	VkExtent2D extent_{};
	std::vector<VkImage> images_;
	std::vector<VkImageView> imageViews_;
	std::vector<VkFramebuffer> framebuffers_;
	std::vector<VkSemaphore> renderFinished_;
	VkRenderPass renderPass_ = VK_NULL_HANDLE;
	/// Same attachments as renderPass_, loading instead of clearing; used by submissions after the first.
	VkRenderPass renderPassLoad_ = VK_NULL_HANDLE;
	VkShaderModule vertModule_ = VK_NULL_HANDLE;
	VkShaderModule fragModule_ = VK_NULL_HANDLE;
	VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
	VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
	VkPipeline pipeline_ = VK_NULL_HANDLE;
	VkBuffer vertexBuffer_ = VK_NULL_HANDLE;
	VkDeviceMemory vertexMemory_ = VK_NULL_HANDLE;
	VkBuffer indexBuffer_ = VK_NULL_HANDLE;
	VkDeviceMemory indexMemory_ = VK_NULL_HANDLE;
	VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
	std::vector<FrameSlot> slots_;
	size_t slotIndex_ = 0;
	uint32_t pendingImageIndex_ = 0;
	VkPresentMode presentMode_ = VkPresentMode::FifoKhr;
	/// Byte distance between consecutive cube uniform blocks (aligned to minUniformBufferOffsetAlignment).
	VkDeviceSize uniformStride_ = 0;
	/// World-space offset of each cube drawn this frame, one per draw call.
	std::vector<CubePlacement> cubePlacements_;
};
} // namespace

std::unique_ptr<IRenderBackend> CreateVulkanRenderer(IBenchWindow& window, const BenchConfig& config)
{
	return std::make_unique<VulkanRenderer>(window, config);
}
} // namespace pmon::lin::pb2
