// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/wsi/BenchWindow.h>
#include <PresentBench2/wsi/WaylandProtocol.h>

#include <xdg-shell-client-protocol.h>

#include <vulkan/vulkan_wayland.h>

#include <cerrno>
#include <format>
#include <poll.h>
#include <stdexcept>
#include <vector>

namespace pmon::lin::pb2 {
namespace {
class WaylandWindow final : public IBenchWindow
{
public:
	WaylandWindow(uint32_t width, uint32_t height)
		: width_(width)
		, height_(height)
	{
		display_ = wl_display_connect(nullptr);
		if (!display_) {
			throw std::runtime_error("wl_display_connect failed");
		}
		try {
			registry_ = wl_display_get_registry(display_);
			if (registry_ == nullptr) {
				throw std::runtime_error("wl_display_get_registry failed");
			}
			if (wl_registry_add_listener(registry_, &kRegistryListener, this) != 0) {
				throw std::runtime_error("wl_registry_add_listener failed");
			}
			if (wl_display_roundtrip(display_) < 0) {
				throw std::runtime_error("wl_display_roundtrip failed while discovering globals");
			}
			if (!compositor_ || !xdgWmBase_) {
				throw std::runtime_error("Wayland compositor or xdg_wm_base missing");
			}

			surface_ = wl_compositor_create_surface(compositor_);
			if (surface_ == nullptr) {
				throw std::runtime_error("wl_compositor_create_surface failed");
			}
			xdgSurface_ = xdg_wm_base_get_xdg_surface(xdgWmBase_, surface_);
			if (xdgSurface_ == nullptr) {
				throw std::runtime_error("xdg_wm_base_get_xdg_surface failed");
			}
			if (xdg_surface_add_listener(xdgSurface_, &kXdgSurfaceListener, this) != 0) {
				throw std::runtime_error("xdg_surface_add_listener failed");
			}
			xdgToplevel_ = xdg_surface_get_toplevel(xdgSurface_);
			if (xdgToplevel_ == nullptr) {
				throw std::runtime_error("xdg_surface_get_toplevel failed");
			}
			if (xdg_toplevel_add_listener(xdgToplevel_, &kXdgToplevelListener, this) != 0) {
				throw std::runtime_error("xdg_toplevel_add_listener failed");
			}
			xdg_toplevel_set_title(xdgToplevel_, "presentbench2");
			xdg_toplevel_set_app_id(xdgToplevel_, "presentbench2");
			xdg_toplevel_set_min_size(xdgToplevel_, (int32_t)width_, (int32_t)height_);
			xdg_toplevel_set_max_size(xdgToplevel_, (int32_t)width_, (int32_t)height_);
			wl_surface_commit(surface_);
			WaitForInitialConfigure_();
		} catch (...) {
			Cleanup_();
			throw;
		}
	}

	~WaylandWindow() override { Cleanup_(); }

	bool ProcessEvents() override
	{
		while (wl_display_prepare_read(display_) != 0) {
			if (wl_display_dispatch_pending(display_) < 0) {
				throw std::runtime_error("wl_display_dispatch_pending failed");
			}
		}
		if (wl_display_flush(display_) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(display_);
			throw std::runtime_error("wl_display_flush failed");
		}

		pollfd pfd{};
		pfd.fd = wl_display_get_fd(display_);
		pfd.events = POLLIN;
		const int pollResult = ::poll(&pfd, 1, 0);
		if (pollResult < 0) {
			wl_display_cancel_read(display_);
			if (errno == EINTR) {
				return !closeRequested_;
			}
			throw std::runtime_error("poll failed while processing Wayland events");
		}
		if (pollResult == 0 || !(pfd.revents & POLLIN)) {
			wl_display_cancel_read(display_);
		} else if (wl_display_read_events(display_) < 0) {
			throw std::runtime_error("wl_display_read_events failed");
		}
		if (wl_display_dispatch_pending(display_) < 0) {
			throw std::runtime_error("wl_display_dispatch_pending failed");
		}
		return !closeRequested_;
	}

	bool CloseRequested() const override { return closeRequested_; }

	std::vector<const char*> RequiredInstanceExtensions() const override
	{
		return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME};
	}

	VkSurfaceKHR CreateSurface(VkInstance instance) override
	{
		VkWaylandSurfaceCreateInfoKHR sci{};
		sci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
		sci.display = display_;
		sci.surface = surface_;
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const VkResult result = vkCreateWaylandSurfaceKHR(instance, &sci, nullptr, &surface);
		if (result != VK_SUCCESS) {
			throw std::runtime_error("vkCreateWaylandSurfaceKHR failed");
		}
		return surface;
	}

	VkExtent2D GetExtent() const override { return {width_, height_}; }

	WsiBackend Backend() const override { return WsiBackend::Wayland; }
private:
	/// Dispatches blocking Wayland events until the compositor configures the XDG surface.
	void WaitForInitialConfigure_()
	{
		while (!configured_) {
			if (wl_display_dispatch(display_) < 0) {
				throw std::runtime_error(
					std::format("wl_display_dispatch failed while waiting for initial xdg_surface configure: error={}",
								wl_display_get_error(display_)));
			}
		}
	}

	/// Releases partially or fully initialized Wayland objects in dependency order.
	void Cleanup_() noexcept
	{
		if (xdgToplevel_) {
			xdg_toplevel_destroy(xdgToplevel_);
		}
		if (xdgSurface_) {
			xdg_surface_destroy(xdgSurface_);
		}
		if (surface_) {
			wl_surface_destroy(surface_);
		}
		if (xdgWmBase_) {
			xdg_wm_base_destroy(xdgWmBase_);
		}
		if (compositor_) {
			wl_compositor_destroy(compositor_);
		}
		if (registry_) {
			wl_registry_destroy(registry_);
		}
		if (display_) {
			wl_display_disconnect(display_);
		}
		xdgToplevel_ = nullptr;
		xdgSurface_ = nullptr;
		surface_ = nullptr;
		xdgWmBase_ = nullptr;
		compositor_ = nullptr;
		registry_ = nullptr;
		display_ = nullptr;
	}

	/// Binds the Wayland globals required to construct the benchmark window.
	static void RegistryGlobal(void* data, wl_registry* registry, uint32_t name, const char* interface,
							   uint32_t version)
	{
		auto* self = static_cast<WaylandWindow*>(data);
		using namespace std::string_literals;
		if (interface == "wl_compositor"s) {
			self->compositor_ = static_cast<wl_compositor*>(
				wl_registry_bind(registry, name, &wl_compositor_interface,
								 SelectWaylandInterfaceVersion(version, kSupportedWaylandCompositorVersion)));
		} else if (interface == "xdg_wm_base"s) {
			self->xdgWmBase_ = static_cast<xdg_wm_base*>(
				wl_registry_bind(registry, name, &xdg_wm_base_interface,
								 SelectWaylandInterfaceVersion(version, kSupportedXdgWmBaseVersion)));
			if (self->xdgWmBase_) {
				xdg_wm_base_add_listener(self->xdgWmBase_, &kXdgWmBaseListener, self);
			}
		}
	}

	static void RegistryGlobalRemove(void*, wl_registry*, uint32_t) {}

	static void XdgWmBasePing(void*, xdg_wm_base* wmBase, uint32_t serial) { xdg_wm_base_pong(wmBase, serial); }

	/// Acknowledges an XDG configure and releases the constructor's configure wait.
	static void XdgSurfaceConfigure(void* data, xdg_surface* surface, uint32_t serial)
	{
		xdg_surface_ack_configure(surface, serial);
		static_cast<WaylandWindow*>(data)->configured_ = true;
	}

	static void XdgToplevelConfigure(void*, xdg_toplevel*, int32_t, int32_t, wl_array*) {}

	static void XdgToplevelClose(void* data, xdg_toplevel*)
	{
		static_cast<WaylandWindow*>(data)->closeRequested_ = true;
	}

	static void XdgToplevelConfigureBounds(void*, xdg_toplevel*, int32_t, int32_t) {}
#ifdef XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION
	static void XdgToplevelWmCapabilities(void*, xdg_toplevel*, wl_array*) {}
#endif

	static constexpr wl_registry_listener kRegistryListener{RegistryGlobal, RegistryGlobalRemove};
	static constexpr xdg_wm_base_listener kXdgWmBaseListener{XdgWmBasePing};
	static constexpr xdg_surface_listener kXdgSurfaceListener{XdgSurfaceConfigure};
#ifdef XDG_TOPLEVEL_WM_CAPABILITIES_SINCE_VERSION
	// Pinned sysroot protocols (wayland-protocols 1.25) predate wm_capabilities; newer headers define the macro.
	static constexpr xdg_toplevel_listener kXdgToplevelListener{XdgToplevelConfigure, XdgToplevelClose,
																XdgToplevelConfigureBounds, XdgToplevelWmCapabilities};
#else
	static constexpr xdg_toplevel_listener kXdgToplevelListener{XdgToplevelConfigure, XdgToplevelClose,
																XdgToplevelConfigureBounds};
#endif

	wl_display* display_ = nullptr;
	wl_registry* registry_ = nullptr;
	wl_compositor* compositor_ = nullptr;
	xdg_wm_base* xdgWmBase_ = nullptr;
	wl_surface* surface_ = nullptr;
	xdg_surface* xdgSurface_ = nullptr;
	xdg_toplevel* xdgToplevel_ = nullptr;
	uint32_t width_ = 0;
	uint32_t height_ = 0;
	bool closeRequested_ = false;
	/// True after the first xdg_surface.configure has been acknowledged.
	bool configured_ = false;
};
} // namespace

std::unique_ptr<IBenchWindow> CreateWaylandWindow(uint32_t width, uint32_t height)
{
	return std::make_unique<WaylandWindow>(width, height);
}
} // namespace pmon::lin::pb2
