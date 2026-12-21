// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/Capabilities.h>
#include <PresentBench2/JsonWriter.h>
#include <PresentBench2/wsi/BenchWindow.h>

#include <string>
#include <vector>

namespace pmon::lin::pb2 {
namespace {
/// Returns true when a Vulkan extension list contains the requested name.
[[nodiscard]] bool IsExtensionPresent_(const std::vector<VkExtensionProperties>& props, const std::string& name)
{
	for (const auto& p : props) {
		if (p.extensionName == name) {
			return true;
		}
	}
	return false;
}

/// Owns a probe VkInstance and, once set, its surface; both are destroyed on every exit path, including a throw.
class ProbeInstance_
{
public:
	/// Takes ownership of `instance`, which must be a valid instance.
	explicit ProbeInstance_(VkInstance instance)
		: instance_(instance)
	{}
	ProbeInstance_(const ProbeInstance_&) = delete;
	ProbeInstance_& operator=(const ProbeInstance_&) = delete;
	/// Destroys the surface (when one was set) before the instance.
	~ProbeInstance_()
	{
		if (surface_ != VK_NULL_HANDLE) {
			vkDestroySurfaceKHR(instance_, surface_, nullptr);
		}
		vkDestroyInstance(instance_, nullptr);
	}

	/// Records the surface created from this instance so it is destroyed first.
	void SetSurface(VkSurfaceKHR surface) { surface_ = surface; }
private:
	/// Instance created by the probe.
	VkInstance instance_ = VK_NULL_HANDLE;
	/// Surface created from `instance_`, or VK_NULL_HANDLE when none was created.
	VkSurfaceKHR surface_ = VK_NULL_HANDLE;
};

[[nodiscard]] WsiCapability ProbeOneWsi(WsiBackend backend, const BenchConfig& config)
{
	WsiCapability report{};
	report.name = WsiName(backend);
	BenchConfig probeCfg = config;
	probeCfg.wsi = backend;
	try {
		auto window = CreateBenchWindow(probeCfg);
		report.connectable = true;

		VkApplicationInfo appInfo{};
		appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
		appInfo.pApplicationName = "presentbench2-caps";
		appInfo.apiVersion = VK_API_VERSION_1_1;
		auto exts = window->RequiredInstanceExtensions();
		VkInstanceCreateInfo ici{};
		ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
		ici.pApplicationInfo = &appInfo;
		ici.enabledExtensionCount = (uint32_t)exts.size();
		ici.ppEnabledExtensionNames = exts.data();
		VkInstance instance = VK_NULL_HANDLE;
		if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
			report.reason = "vkCreateInstance failed";
			return report;
		}
		ProbeInstance_ probe(instance);
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		try {
			surface = window->CreateSurface(instance);
		} catch (const std::exception& ex) {
			report.reason = ex.what();
			return report;
		}
		probe.SetSurface(surface);

		uint32_t physCount = 0;
		vkEnumeratePhysicalDevices(instance, &physCount, nullptr);
		// The probe reads the surface limits of the device the benchmark will use.
		const uint32_t deviceIndex = config.deviceIndex.value_or(0u);
		if (deviceIndex < physCount) {
			std::vector<VkPhysicalDevice> phys(physCount);
			vkEnumeratePhysicalDevices(instance, &physCount, phys.data());
			const VkPhysicalDevice device = phys[deviceIndex];
			VkSurfaceCapabilitiesKHR caps{};
			if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, surface, &caps) == VK_SUCCESS) {
				report.minImageCount = caps.minImageCount;
				report.maxImageCount = caps.maxImageCount;
			}
			uint32_t modeCount = 0;
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &modeCount, nullptr);
			std::vector<VkPresentModeKHR> modes(modeCount);
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &modeCount, modes.data());
			for (const auto mode : modes) {
				switch (mode) {
				case VK_PRESENT_MODE_IMMEDIATE_KHR:
					report.presentModes.emplace_back("\"immediate\"");
					break;
				case VK_PRESENT_MODE_MAILBOX_KHR:
					report.presentModes.emplace_back("\"mailbox\"");
					break;
				case VK_PRESENT_MODE_FIFO_KHR:
					report.presentModes.emplace_back("\"fifo\"");
					break;
				case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
					report.presentModes.emplace_back("\"fifo-relaxed\"");
					break;
				default:
					break;
				}
			}
		}
	} catch (const std::exception& ex) {
		report.connectable = false;
		report.reason = ex.what();
	}
	return report;
}
} // namespace

CapabilityReport ProbeCapabilities(const BenchConfig& config)
{
	CapabilityReport report{};
	report.wsi.push_back(ProbeOneWsi(WsiBackend::Wayland, config));
	report.wsi.push_back(ProbeOneWsi(WsiBackend::Xcb, config));

	VkApplicationInfo appInfo{};
	appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
	appInfo.pApplicationName = "presentbench2-caps";
	appInfo.apiVersion = VK_API_VERSION_1_1;
	VkInstanceCreateInfo ici{};
	ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	ici.pApplicationInfo = &appInfo;
	VkInstance instance = VK_NULL_HANDLE;
	if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
		return report;
	}
	const ProbeInstance_ probe(instance);

	uint32_t physCount = 0;
	vkEnumeratePhysicalDevices(instance, &physCount, nullptr);
	std::vector<VkPhysicalDevice> phys(physCount);
	vkEnumeratePhysicalDevices(instance, &physCount, phys.data());
	for (uint32_t i = 0; i < physCount; ++i) {
		DeviceCapability device{};
		device.index = i;
		VkPhysicalDeviceProperties props{};
		vkGetPhysicalDeviceProperties(phys[i], &props);
		device.name = props.deviceName;
		device.isCpu = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;

		uint32_t extCount = 0;
		vkEnumerateDeviceExtensionProperties(phys[i], nullptr, &extCount, nullptr);
		std::vector<VkExtensionProperties> exts(extCount);
		vkEnumerateDeviceExtensionProperties(phys[i], nullptr, &extCount, exts.data());
		device.presentTimingExt = IsExtensionPresent_(exts, "VK_EXT_present_timing");
		device.presentId2 = IsExtensionPresent_(exts, "VK_KHR_present_id2");
		device.presentWait2 = IsExtensionPresent_(exts, "VK_KHR_present_wait2");

		VkPhysicalDeviceDriverProperties driverProps{};
		driverProps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES;
		VkPhysicalDeviceProperties2 props2{};
		props2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
		props2.pNext = &driverProps;
		vkGetPhysicalDeviceProperties2(phys[i], &props2);
		if (driverProps.driverInfo[0] != '\0') {
			device.driverInfo = driverProps.driverInfo;
		}
		report.devices.push_back(std::move(device));
	}
	return report;
}

std::string CapabilitiesToJson(const CapabilityReport& report)
{
	std::vector<std::string> wsiObjs;
	for (const auto& w : report.wsi) {
		JsonObject o;
		o.SetString("name", w.name);
		o.SetBool("connectable", w.connectable);
		o.SetString("reason", w.reason);
		o.SetUInt("minImageCount", w.minImageCount);
		o.SetUInt("maxImageCount", w.maxImageCount);
		o.SetArray("presentModes", w.presentModes);
		wsiObjs.push_back(o.Str());
	}
	std::vector<std::string> deviceObjs;
	for (const auto& d : report.devices) {
		JsonObject o;
		o.SetUInt("index", d.index);
		o.SetString("name", d.name);
		o.SetString("driverInfo", d.driverInfo);
		o.SetBool("isCpu", d.isCpu);
		o.SetBool("presentTimingExt", d.presentTimingExt);
		o.SetBool("presentId2", d.presentId2);
		o.SetBool("presentWait2", d.presentWait2);
		deviceObjs.push_back(o.Str());
	}
	JsonObject root;
	root.SetArray("wsi", wsiObjs);
	root.SetArray("devices", deviceObjs);
	return root.Str();
}
} // namespace pmon::lin::pb2
