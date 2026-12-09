// Copyright (C) 2026 Intel Corporation
// SPDX-License-Identifier: MIT

#include <PresentBench2/wsi/BenchWindow.h>

#include <xcb/xcb.h>

#include <vulkan/vulkan_xcb.h>

#include <array>
#include <cstdlib>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

namespace pmon::lin::pb2 {
namespace {
/// Throws with X11 context when a checked XCB request fails.
void CheckXcbRequest_(xcb_connection_t* pConnection, xcb_void_cookie_t cookie, const std::string& operation)
{
	xcb_generic_error_t* pError = xcb_request_check(pConnection, cookie);
	if (pError == nullptr) {
		return;
	}
	const uint8_t errorCode = pError->error_code;
	std::free(pError);
	throw std::runtime_error(std::format("{} failed with X11 error {}", operation, errorCode));
}

class XcbWindow final : public IBenchWindow
{
public:
	XcbWindow(uint32_t width, uint32_t height)
		: width_(width)
		, height_(height)
	{
		int screenIndex = 0;
		connection_ = xcb_connect(nullptr, &screenIndex);
		if (!connection_ || xcb_connection_has_error(connection_)) {
			if (connection_) {
				xcb_disconnect(connection_);
				connection_ = nullptr;
			}
			throw std::runtime_error("xcb_connect failed");
		}
		try {
			const xcb_setup_t* setup = xcb_get_setup(connection_);
			xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
			for (int i = 0; i < screenIndex; ++i) {
				xcb_screen_next(&iter);
			}
			screen_ = iter.data;
			window_ = xcb_generate_id(connection_);
			const uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_EVENT_MASK;
			const std::array values{
				screen_->black_pixel,
				(uint32_t)(XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_EXPOSURE),
			};
			CheckXcbRequest_(connection_,
							 xcb_create_window_checked(connection_, XCB_COPY_FROM_PARENT, window_, screen_->root, 0, 0,
													   (uint16_t)width_, (uint16_t)height_, 0,
													   XCB_WINDOW_CLASS_INPUT_OUTPUT, screen_->root_visual, mask,
													   values.data()),
							 "xcb_create_window");

			xcb_intern_atom_cookie_t protoCookie = xcb_intern_atom(connection_, 0, 12, "WM_PROTOCOLS");
			xcb_intern_atom_cookie_t deleteCookie = xcb_intern_atom(connection_, 0, 16, "WM_DELETE_WINDOW");
			xcb_intern_atom_reply_t* protoReply = xcb_intern_atom_reply(connection_, protoCookie, nullptr);
			xcb_intern_atom_reply_t* deleteReply = xcb_intern_atom_reply(connection_, deleteCookie, nullptr);
			if (!protoReply || !deleteReply) {
				free(protoReply);
				free(deleteReply);
				throw std::runtime_error("failed to intern WM_DELETE_WINDOW atoms");
			}
			wmDeleteAtom_ = deleteReply->atom;
			const xcb_atom_t protocolsAtom = protoReply->atom;
			free(protoReply);
			free(deleteReply);
			CheckXcbRequest_(connection_,
							 xcb_change_property_checked(connection_, XCB_PROP_MODE_REPLACE, window_, protocolsAtom,
														 XCB_ATOM_ATOM, 32, 1, &wmDeleteAtom_),
							 "xcb_change_property(WM_PROTOCOLS)");

			const std::string title = "presentbench2";
			CheckXcbRequest_(connection_,
							 xcb_change_property_checked(connection_, XCB_PROP_MODE_REPLACE, window_, XCB_ATOM_WM_NAME,
														 XCB_ATOM_STRING, 8, (uint32_t)title.size(), title.data()),
							 "xcb_change_property(WM_NAME)");

			xcb_intern_atom_cookie_t sizeHintsCookie = xcb_intern_atom(connection_, 0, 15, "WM_NORMAL_HINTS");
			xcb_intern_atom_reply_t* pSizeHintsReply = xcb_intern_atom_reply(connection_, sizeHintsCookie, nullptr);
			if (pSizeHintsReply == nullptr) {
				throw std::runtime_error("failed to intern WM_NORMAL_HINTS atom");
			}
			const xcb_atom_t sizeHintsAtom = pSizeHintsReply->atom;
			free(pSizeHintsReply);
			std::array<uint32_t, 18> sizeHints{};
			sizeHints[0] = (1u << 4) | (1u << 5);
			sizeHints[5] = width_;
			sizeHints[6] = height_;
			sizeHints[7] = width_;
			sizeHints[8] = height_;
			CheckXcbRequest_(connection_,
							 xcb_change_property_checked(connection_, XCB_PROP_MODE_REPLACE, window_, sizeHintsAtom,
														 XCB_ATOM_WM_SIZE_HINTS, 32, (uint32_t)sizeHints.size(),
														 sizeHints.data()),
							 "xcb_change_property(WM_NORMAL_HINTS)");

			CheckXcbRequest_(connection_, xcb_map_window_checked(connection_, window_), "xcb_map_window");
			if (xcb_flush(connection_) <= 0) {
				throw std::runtime_error("xcb_flush failed while mapping the window");
			}
		} catch (...) {
			Cleanup_();
			throw;
		}
	}

	~XcbWindow() override { Cleanup_(); }

	bool ProcessEvents() override
	{
		const int connectionError = xcb_connection_has_error(connection_);
		if (connectionError != 0) {
			throw std::runtime_error(std::format("XCB connection failed with error {}", connectionError));
		}
		while (true) {
			xcb_generic_event_t* event = xcb_poll_for_event(connection_);
			if (!event) {
				break;
			}
			const uint8_t type = event->response_type & ~0x80;
			if (type == XCB_CLIENT_MESSAGE) {
				const auto* cm = reinterpret_cast<xcb_client_message_event_t*>(event);
				if (cm->data.data32[0] == wmDeleteAtom_) {
					closeRequested_ = true;
				}
			}
			free(event);
		}
		return !closeRequested_;
	}

	bool CloseRequested() const override { return closeRequested_; }

	std::vector<const char*> RequiredInstanceExtensions() const override
	{
		return {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME};
	}

	VkSurfaceKHR CreateSurface(VkInstance instance) override
	{
		VkXcbSurfaceCreateInfoKHR sci{};
		sci.sType = VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR;
		sci.connection = connection_;
		sci.window = window_;
		VkSurfaceKHR surface = VK_NULL_HANDLE;
		const VkResult result = vkCreateXcbSurfaceKHR(instance, &sci, nullptr, &surface);
		if (result != VK_SUCCESS) {
			throw std::runtime_error("vkCreateXcbSurfaceKHR failed");
		}
		return surface;
	}

	VkExtent2D GetExtent() const override { return {width_, height_}; }

	WsiBackend Backend() const override { return WsiBackend::Xcb; }
private:
	/// Releases the XCB window and connection after complete or partial construction.
	void Cleanup_() noexcept
	{
		if (connection_) {
			if (window_) {
				xcb_destroy_window(connection_, window_);
			}
			xcb_disconnect(connection_);
		}
		window_ = 0;
		connection_ = nullptr;
		screen_ = nullptr;
	}

	xcb_connection_t* connection_ = nullptr;
	xcb_screen_t* screen_ = nullptr;
	xcb_window_t window_ = 0;
	xcb_atom_t wmDeleteAtom_ = 0;
	uint32_t width_ = 0;
	uint32_t height_ = 0;
	bool closeRequested_ = false;
};
} // namespace

std::unique_ptr<IBenchWindow> CreateXcbWindow(uint32_t width, uint32_t height)
{
	return std::make_unique<XcbWindow>(width, height);
}
} // namespace pmon::lin::pb2
