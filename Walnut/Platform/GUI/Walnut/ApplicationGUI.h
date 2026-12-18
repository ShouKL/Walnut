#pragma once

#include "Walnut/Layer.h"
#include "Walnut/Image.h"

#include <string>
#include <vector>
#include <queue>
#include <mutex>
#include <memory>
#include <functional>
#include <filesystem>

#include "imgui.h"
#include "backends/imgui_impl_vulkan.h"

#include "vulkan/vulkan.h"

void check_vk_result(VkResult err);

struct GLFWwindow;

namespace Walnut {

	struct ApplicationSpecification
	{
		std::string Name = "Walnut App";
		std::string Version;
		uint32_t Width = 1600;
		uint32_t Height = 900;

		std::filesystem::path IconPath;

		bool WindowResizeable = true;

		// Uses custom Walnut titlebar instead
		// of Windows default
		bool CustomTitlebar = false;

		// Uses a dockspace which takes up the
		// entire window
		bool UseDockspace = true;

		// Window will be created in the center
		// of primary monitor
		bool CenterWindow = false;
	};

	class Application
	{
	public:
		Application(const ApplicationSpecification& applicationSpecification = ApplicationSpecification());
		~Application();

		static Application& Get();

		void Run();
		void SetMenubarCallback(const std::function<void()>& menubarCallback);

	// 标题栏第二行图标区（导航/保存/撤销/重做），由应用注入绘制。
	// 返回值：鼠标当前是否落在这些可交互图标上。宿主据此不把该区域算作
	// 标题栏拖动区，否则 WM_NCHITTEST 会返回 HTCAPTION，鼠标事件被系统吞掉。
	void SetTitlebarIconsCallback(const std::function<bool()>& cb);
	void SetShutdownCallback(const std::function<void()>& cb) { m_ShutdownCallback = cb; }

		template<typename T>
		void PushLayer()
		{
			static_assert(std::is_base_of<Layer, T>::value, "Pushed type is not subclass of Layer!");
			m_LayerStack.emplace_back(std::make_shared<T>())->OnAttach();
		}

		void PushLayer(const std::shared_ptr<Layer>& layer) { m_LayerStack.emplace_back(layer); layer->OnAttach(); }

		const std::vector<std::shared_ptr<Layer>>& GetLayerStack() const { return m_LayerStack; }

		void Close();

		bool IsMaximized() const;
		std::shared_ptr<Image> GetApplicationIcon() const { return m_AppHeaderIcon; }

		float GetTime();
		GLFWwindow* GetWindowHandle() const { return m_WindowHandle; }
		bool IsTitleBarHovered() const { return m_TitleBarHovered; }

		static VkInstance GetInstance();
		static VkPhysicalDevice GetPhysicalDevice();
		static VkDevice GetDevice();

		static VkCommandBuffer GetCommandBuffer(bool begin);
		static void FlushCommandBuffer(VkCommandBuffer commandBuffer);

		static void SubmitResourceFree(std::function<void()>&& func);

		static ImFont* GetFont(const std::string& name);

		template<typename Func>
		void QueueEvent(Func&& func)
		{
			m_EventQueue.push(func);
		}

		static ImGui_ImplVulkanH_Window* GetMainWindowData();
		static VkCommandBuffer GetActiveCommandBuffer();

		// 启动画面：加载/扫描期间主动泵消息并更新状态文字
		static void PumpSplash();
		static void SetSplashStatus(const char* status);
		static void SetSplashProgress(float progress, const char* status = nullptr);
		// RGB 0xRRGGBB；让启动页跟随宿主主题
		static void SetSplashTheme(unsigned bgTop, unsigned bgBottom,
			unsigned accent, unsigned text, unsigned muted);
		static bool HasSplash();

		// 左侧固定栏占用的宽度：DockSpace 会整体右移该距离（0 = 旧行为）
		static void  SetDockspaceLeftInset(float inset);
		static float GetDockspaceLeftInset();


		// 请求在下一帧开始时重建字体图集（插件换字体用）。
		// path 为空表示沿用当前字体列表，仅重新上传。
		void RequestFontReload(const char* path, float pixels);
		static bool HasPendingFontReload();
	private:
		void Init();
		void Shutdown();

		// For custom titlebars
		void UI_DrawTitlebar(float& outTitlebarHeight);
		void UI_DrawMenubar();
	private:
		ApplicationSpecification m_Specification;
		GLFWwindow* m_WindowHandle = nullptr;
		bool m_Running = false;

		float m_TimeStep = 0.0f;
		float m_FrameTime = 0.0f;
		float m_LastFrameTime = 0.0f;

		bool m_TitleBarHovered = false;

		std::vector<std::shared_ptr<Layer>> m_LayerStack;
		std::function<void()> m_MenubarCallback;
	std::function<bool()> m_TitlebarIconsCallback;
	std::function<void()> m_ShutdownCallback;

		std::mutex m_EventQueueMutex;
		std::queue<std::function<void()>> m_EventQueue;

		// Resources
		// TODO(Yan): move out of application class since this can't be tied
		//            to application lifetime
		std::shared_ptr<Walnut::Image> m_AppHeaderIcon;
		std::shared_ptr<Walnut::Image> m_IconClose;
		std::shared_ptr<Walnut::Image> m_IconMinimize;
		std::shared_ptr<Walnut::Image> m_IconMaximize;
		std::shared_ptr<Walnut::Image> m_IconRestore;
	};

	// Implemented by CLIENT
	Application* CreateApplication(int argc, char** argv);
}