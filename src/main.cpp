#define GLFW_INCLUDE_NONE
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <cstdlib>

import std;
import vulkan;
import fmt;

template <typename... Ts>
    requires(std::same_as<std::remove_cvref_t<Ts>, Ts> && ...)
class [[nodiscard]] Error {
public:
    using ReasonType = std::variant<std::monostate, Ts...>;

    template <typename T>
        requires(std::same_as<std::remove_cvref_t<T>, Ts> || ...)
    explicit constexpr Error(T&& value) noexcept(
        std::is_nothrow_constructible_v<ReasonType, std::in_place_type_t<std::remove_cvref_t<T>>, T>
    )
        : m_reason { std::in_place_type<std::remove_cvref_t<T>>, std::forward<T>(value) }
    {
    }

    [[nodiscard]] static constexpr auto to_error() noexcept -> auto
    {
        return []<typename T>
            requires std::constructible_from<Error, T>
        [[nodiscard]] (T&& value) static constexpr noexcept( // NOLINT(cppcoreguidelines-missing-std-forward)
            std::is_nothrow_constructible_v<Error, T>
        ) -> Error {
            return Error { std::forward<T>(value) };
        };
    }

    template <typename Self>
    [[nodiscard]] constexpr auto reason(this Self&& self) noexcept -> auto&&
    {
        return std::forward<Self>(self).m_reason;
    }

private:
    ReasonType m_reason { };
};

template <typename T>
concept VkToStringable = requires(T&& value) {
    { vk::to_string(std::forward<T>(value)) } -> std::same_as<std::string>;
};

template <typename CharT>
concept FmtCodeUnit = requires(const CharT* str) {
    { fmt::format(str) } -> std::same_as<std::basic_string<CharT>>;
};

template <typename T, typename CharT>
    requires VkToStringable<T> && FmtCodeUnit<CharT>
struct fmt::formatter<T, CharT> : fmt::formatter<std::basic_string<CharT>, CharT> {
    using Context = fmt::basic_format_context<fmt::basic_appender<CharT>, CharT>;

    [[nodiscard]] constexpr auto format(
        const T& value,
        Context& context
    ) const -> Context::iterator
    {
        return fmt::formatter<std::basic_string<CharT>, CharT>::format(
            std::ranges::to<std::basic_string<CharT>>(vk::to_string(value)),
            context
        );
    }
};

template <typename T>
    requires(!std::is_const_v<T>)
[[nodiscard]] constexpr auto store_into(T& out) noexcept -> auto
{
    return [&out]<typename U>
        requires std::is_assignable_v<T&, U>
    (U&& value) constexpr noexcept( // NOLINT(cppcoreguidelines-missing-std-forward)
        std::is_nothrow_assignable_v<T&, U>
    ) -> void {
        out = std::forward<U>(value);
    };
}

class Application {
public:
    enum class Result : std::uint8_t {
        eSuccess,
        eErrorGlfwInit,
        eErrorGlfwCreateWindow,
        eErrorGlfwGetRequiredInstanceExtensions,
        eErrorPhysicalDeviceNoneSuitable,
        eErrorFileOpen,
        eErrorFileTellg,
        eErrorFileSize,
        eErrorFileSeekg,
        eErrorFileRead,
    };

    using ApplicationError = Error<vk::Result, Result>;

    explicit Application() noexcept
    {
        m_valid = create_window()
                      .and_then(std::bind_front<&Application::create_instance>(this))
                      .and_then(std::bind_front<&Application::create_surface>(this))
                      .and_then(std::bind_front<&Application::pick_physical_device>(this))
                      .and_then(std::bind_front<&Application::create_device>(this))
                      .and_then(std::bind_front<&Application::create_swapchain>(this))
                      .and_then(std::bind_front<&Application::create_image_views>(this))
                      .and_then(std::bind_front<&Application::create_graphics_pipeline>(this))
                      .and_then(std::bind_front<&Application::create_command_pool>(this))
                      .and_then(std::bind_front<&Application::allocate_command_buffers>(this))
                      .and_then(std::bind_front<&Application::create_synchronization_objects>(this))
                      .has_value();
    }

    Application(const Application&) = delete;
    auto operator=(const Application&) -> Application& = delete;
    Application(Application&&) noexcept = delete;
    auto operator=(Application&&) noexcept -> Application& = delete;

    ~Application() noexcept
    {
        glfwTerminate();
    }

    // TODO: puszek_997 - loop func?
    auto run() noexcept -> void
    {
        while (glfwWindowShouldClose(m_window) == GLFW_FALSE) {
            glfwPollEvents();
        }
    }

    [[nodiscard]] auto valid() const noexcept -> bool
    {
        return m_valid;
    }

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return m_valid;
    }

private:
    // TODO: puszek_997 - czy to napewno tutaj?
    static constexpr std::size_t MAX_FRAMES_IN_FLIGHT { 2 };
    static constexpr const char* APPLICATION_NAME { "Hello Triangle" };
    static constexpr std::uint32_t VULKAN_API_VERSION { vk::ApiVersion14 };
    static constexpr std::uint32_t WIDTH { 800 };
    static constexpr std::uint32_t HEIGHT { 600 };
#ifdef NDEBUG
    static constexpr std::array<const char*, 1> INSTANCE_EXTENSIONS {
        vk::KHRGetSurfaceCapabilities2ExtensionName,
    };
    static constexpr std::array<const char*, 0> VALIDATION_LAYERS { };
#else
    static constexpr std::array<const char*, 2> INSTANCE_EXTENSIONS {
        vk::KHRGetSurfaceCapabilities2ExtensionName,
        vk::EXTDebugUtilsExtensionName,
    };
    static constexpr std::array<const char*, 1> VALIDATION_LAYERS {
        "VK_LAYER_KHRONOS_validation",
    };
#endif
    static constexpr std::array<const char*, 1> DEVICE_EXTENSIONS {
        vk::KHRSwapchainExtensionName,
    };

    using PhysicalDeviceFeatureChain = vk::StructureChain<
        vk::PhysicalDeviceFeatures2,
        vk::PhysicalDeviceVulkan11Features,
        vk::PhysicalDeviceVulkan13Features,
        vk::PhysicalDeviceMaintenance5Features
    >;

    [[nodiscard]] auto create_window() noexcept -> std::expected<void, ApplicationError>
    {
        glfwInitHint(GLFW_PLATFORM, GLFW_ANY_PLATFORM);
        glfwInitHint(GLFW_JOYSTICK_HAT_BUTTONS, GLFW_TRUE);
        glfwInitHint(GLFW_ANGLE_PLATFORM_TYPE, GLFW_ANGLE_PLATFORM_TYPE_NONE);
        glfwInitHint(GLFW_COCOA_CHDIR_RESOURCES, GLFW_TRUE);
        glfwInitHint(GLFW_COCOA_MENUBAR, GLFW_TRUE);
        glfwInitHint(GLFW_WAYLAND_LIBDECOR, GLFW_WAYLAND_PREFER_LIBDECOR);
        glfwInitHint(GLFW_X11_XCB_VULKAN_SURFACE, GLFW_TRUE);
        if (glfwInit() == GLFW_FALSE) {
            return std::expected<void, ApplicationError> { std::unexpect, Result::eErrorGlfwInit };
        }

        glfwWindowHint(GLFW_AUTO_ICONIFY, GLFW_TRUE);
        glfwWindowHint(GLFW_TRANSPARENT_FRAMEBUFFER, GLFW_FALSE);
        glfwWindowHint(GLFW_RED_BITS, 8);
        glfwWindowHint(GLFW_GREEN_BITS, 8);
        glfwWindowHint(GLFW_BLUE_BITS, 8);
        glfwWindowHint(GLFW_ALPHA_BITS, 8);
        glfwWindowHint(GLFW_DEPTH_BITS, 24);
        glfwWindowHint(GLFW_STENCIL_BITS, 8);
        glfwWindowHint(GLFW_AUX_BUFFERS, 0);
        glfwWindowHint(GLFW_SAMPLES, 0);
        glfwWindowHint(GLFW_REFRESH_RATE, GLFW_DONT_CARE);
        glfwWindowHint(GLFW_STEREO, GLFW_FALSE);
        glfwWindowHint(GLFW_SRGB_CAPABLE, GLFW_FALSE);
        glfwWindowHint(GLFW_DOUBLEBUFFER, GLFW_TRUE);
        glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
        glfwWindowHint(GLFW_WIN32_KEYBOARD_MENU, GLFW_FALSE);
        glfwWindowHintString(GLFW_COCOA_FRAME_NAME, "");
        glfwWindowHintString(GLFW_WAYLAND_APP_ID, "");
        glfwWindowHintString(GLFW_X11_CLASS_NAME, "");
        glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "");
        m_window = glfwCreateWindow(
            static_cast<std::int32_t>(WIDTH),
            static_cast<std::int32_t>(HEIGHT),
            APPLICATION_NAME,
            nullptr,
            nullptr
        );
        if (m_window == nullptr) {
            return std::expected<void, ApplicationError> { std::unexpect, Result::eErrorGlfwCreateWindow };
        }

        return std::expected<void, ApplicationError> { std::in_place };
    }

    [[nodiscard]] auto create_instance() noexcept -> std::expected<void, ApplicationError>
    {
        static constexpr vk::ApplicationInfo APPLICATION_INFO {
            .pApplicationName = APPLICATION_NAME,
            .applicationVersion = vk::makeVersion(0, 1, 0),
            .pEngineName = "No Engine",
            .engineVersion = vk::makeVersion(0, 1, 0),
            .apiVersion = VULKAN_API_VERSION,
        };

        std::uint32_t required_instance_extension_count { 0 };
        const char* const* const required_instance_extension_names { glfwGetRequiredInstanceExtensions(&required_instance_extension_count) };
        if (required_instance_extension_names == nullptr) {
            return std::expected<void, ApplicationError> { std::unexpect, Result::eErrorGlfwGetRequiredInstanceExtensions };
        }

        std::vector<const char*> required_instance_extensions {
            std::from_range,
            INSTANCE_EXTENSIONS
        };
        required_instance_extensions.append_range(
            std::views::counted(
                required_instance_extension_names,
                required_instance_extension_count
            )
        );

        const vk::InstanceCreateInfo instance_create_info {
            .pApplicationInfo = &APPLICATION_INFO,
            .enabledLayerCount = static_cast<std::uint32_t>(VALIDATION_LAYERS.size()),
            .ppEnabledLayerNames = VALIDATION_LAYERS.data(),
            .enabledExtensionCount = static_cast<std::uint32_t>(required_instance_extensions.size()),
            .ppEnabledExtensionNames = required_instance_extensions.data(),
        };

        return m_context
            .createInstance(instance_create_info)
            .transform(store_into(m_instance))
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto create_surface() noexcept -> std::expected<void, ApplicationError>
    {
        VkSurfaceKHR surface { nullptr };
        if (vk::Result result {
                glfwCreateWindowSurface(*m_instance, m_window, nullptr, &surface),
            };
            result != vk::Result::eSuccess) {
            return std::expected<void, ApplicationError> { std::unexpect, result };
        }

        m_surface = vk::raii::SurfaceKHR(m_instance, surface);

        return std::expected<void, ApplicationError> { std::in_place };
    }

    [[nodiscard]] auto pick_physical_device() noexcept -> std::expected<void, ApplicationError>
    {
        return m_instance
            .enumeratePhysicalDevices()
            .transform(
                std::views::filter([] [[nodiscard]] (const vk::raii::PhysicalDevice& physical_device) static noexcept -> bool {
                    if (physical_device.getProperties2().properties.apiVersion < VULKAN_API_VERSION) {
                        return false;
                    }

                    const PhysicalDeviceFeatureChain features2 {
                        physical_device
                            .getFeatures2<
                                vk::PhysicalDeviceFeatures2,
                                vk::PhysicalDeviceVulkan11Features,
                                vk::PhysicalDeviceVulkan13Features,
                                vk::PhysicalDeviceMaintenance5Features
                            >(),
                    };

                    return static_cast<bool>(features2.get<vk::PhysicalDeviceVulkan11Features>().shaderDrawParameters)
                        && static_cast<bool>(features2.get<vk::PhysicalDeviceVulkan13Features>().synchronization2)
                        && static_cast<bool>(features2.get<vk::PhysicalDeviceVulkan13Features>().dynamicRendering)
                        && static_cast<bool>(features2.get<vk::PhysicalDeviceMaintenance5Features>().maintenance5);
                })
                | std::ranges::to<std::vector<vk::raii::PhysicalDevice>>()
            )
            .and_then(
                [] [[nodiscard]] (
                    const std::vector<vk::raii::PhysicalDevice>& physical_devices
                ) static noexcept -> std::expected<std::vector<vk::raii::PhysicalDevice>, vk::Result> {
                    std::vector<vk::raii::PhysicalDevice> physical_devices_with_extensions { };
                    physical_devices_with_extensions.reserve(physical_devices.size());

                    for (const vk::raii::PhysicalDevice& physical_device : physical_devices) {
                        bool has_extensions { false };
                        if (std::expected<void, vk::Result> result {
                                physical_device
                                    .enumerateDeviceExtensionProperties()
                                    .transform(
                                        [] [[nodiscard]] (
                                            const std::vector<vk::ExtensionProperties>& properties
                                        ) static constexpr noexcept -> bool {
                                            std::vector<std::string_view> extension_names {
                                                properties
                                                    | std::views::transform(&vk::ExtensionProperties::extensionName)
                                                    | std::ranges::to<std::vector<std::string_view>>(),
                                            };

                                            std::ranges::sort(extension_names);
                                            return std::ranges::includes(extension_names, DEVICE_EXTENSIONS);
                                        }
                                    )
                                    .transform(store_into(has_extensions)),
                            };
                            !result.has_value()) {
                            return std::expected<std::vector<vk::raii::PhysicalDevice>, vk::Result> { std::unexpect, result.error() };
                        }

                        if (has_extensions) {
                            physical_devices_with_extensions.emplace_back(physical_device);
                        }
                    }

                    return std::expected<std::vector<vk::raii::PhysicalDevice>, vk::Result> { std::in_place, std::move(physical_devices_with_extensions) };
                }
            )
            .transform_error(ApplicationError::to_error())
            .and_then(
                [this] [[nodiscard]] (
                    const std::vector<vk::raii::PhysicalDevice>& physical_devices
                ) noexcept -> std::expected<void, ApplicationError> {
                    for (const vk::raii::PhysicalDevice& physical_device : physical_devices) {
                        for (
                            const auto [index, queue_family_properties2] :
                            physical_device.getQueueFamilyProperties2()
                                | std::views::as_const
                                | std::views::enumerate
                        ) {
                            vk::Bool32 surface_support { vk::False };
                            if (std::expected<void, ApplicationError> result {
                                    physical_device
                                        .getSurfaceSupportKHR(static_cast<std::uint32_t>(index), *m_surface)
                                        .transform(store_into(surface_support))
                                        .transform_error(ApplicationError::to_error()),
                                };
                                !result.has_value()) {
                                return result;
                            }

                            if (
                                static_cast<bool>(queue_family_properties2.queueFamilyProperties.queueFlags & vk::QueueFlagBits::eGraphics)
                                && static_cast<bool>(surface_support)
                            ) {
                                m_physical_device = physical_device;
                                m_queue_family_index = static_cast<std::uint32_t>(index);
                                return std::expected<void, ApplicationError> { std::in_place };
                            }
                        }
                    }

                    return std::expected<void, ApplicationError> { std::unexpect, Result::eErrorPhysicalDeviceNoneSuitable };
                }
            );
    }

    [[nodiscard]] auto create_device() noexcept -> std::expected<void, ApplicationError>
    {
        static constexpr std::array<float, 1> QUEUE_PRIORITIES { 0.5F };
        const std::array<vk::DeviceQueueCreateInfo, 1> device_queue_create_infos {
            {
                {
                    .queueFamilyIndex = m_queue_family_index,
                    .queueCount = static_cast<std::uint32_t>(QUEUE_PRIORITIES.size()),
                    .pQueuePriorities = QUEUE_PRIORITIES.data(),
                },
            },
        };

        const PhysicalDeviceFeatureChain feature_chain {
            {

            },
            {
                .shaderDrawParameters = vk::True,
            },
            {
                .synchronization2 = vk::True,
                .dynamicRendering = vk::True,
            },
            {
                .maintenance5 = vk::True,
            },
        };

        const vk::DeviceCreateInfo device_create_info {
            .pNext = &feature_chain.get<vk::PhysicalDeviceFeatures2>(),
            .queueCreateInfoCount = static_cast<std::uint32_t>(device_queue_create_infos.size()),
            .pQueueCreateInfos = device_queue_create_infos.data(),
            .enabledExtensionCount = static_cast<std::uint32_t>(DEVICE_EXTENSIONS.size()),
            .ppEnabledExtensionNames = DEVICE_EXTENSIONS.data(),
        };

        return m_physical_device
            .createDevice(device_create_info)
            .transform(store_into(m_device))
            .transform([this] noexcept -> void {
                const vk::DeviceQueueInfo2 device_queue_info2 {
                    .queueFamilyIndex = m_queue_family_index,
                    .queueIndex = 0,
                };

                m_queue = m_device.getQueue2(device_queue_info2);
            })
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto create_swapchain() noexcept -> std::expected<void, ApplicationError>
    {
        static constexpr auto GET_SURFACE_CAPABILITIES2_KHR {
            static_cast<
                std::expected<vk::SurfaceCapabilities2KHR, vk::Result> (
                    vk::raii::PhysicalDevice::*
                )(
                    const vk::PhysicalDeviceSurfaceInfo2KHR&
                ) const
            >(&vk::raii::PhysicalDevice::getSurfaceCapabilities2KHR),
        };

        using SwapchainProperties = std::tuple<vk::SurfaceCapabilities2KHR, std::uint32_t, vk::PresentModeKHR>;

        const vk::PhysicalDeviceSurfaceInfo2KHR physical_device_surface_info2_khr {
            .surface = *m_surface,
        };

        return m_physical_device
            .getSurfaceFormats2KHR(physical_device_surface_info2_khr)
            .transform([this](const std::vector<vk::SurfaceFormat2KHR>& surface_formats) constexpr noexcept -> void {
                static constexpr vk::SurfaceFormatKHR SURFACE_FORMAT_KHR {
                    .format = vk::Format::eB8G8R8A8Srgb,
                    .colorSpace = vk::ColorSpaceKHR::eSrgbNonlinear,
                };

                const auto surface_format_it {
                    std::ranges::find(
                        surface_formats,
                        SURFACE_FORMAT_KHR,
                        &vk::SurfaceFormat2KHR::surfaceFormat
                    ),
                };

                m_swapchain_surface_format2_khr = surface_format_it != surface_formats.end() ? *surface_format_it : surface_formats.front();
            })
            .and_then(std::bind_front<GET_SURFACE_CAPABILITIES2_KHR>(&m_physical_device, physical_device_surface_info2_khr))
            .transform(
                [this] [[nodiscard]] (const vk::SurfaceCapabilities2KHR& surface_capabilities2_khr) noexcept -> vk::SurfaceCapabilities2KHR {
                    if (surface_capabilities2_khr.surfaceCapabilities.currentExtent.width != std::numeric_limits<std::uint32_t>::max()) {
                        m_swapchain_extent = surface_capabilities2_khr.surfaceCapabilities.currentExtent;
                        return surface_capabilities2_khr;
                    }

                    std::int32_t width { 0 };
                    std::int32_t height { 0 };
                    glfwGetFramebufferSize(m_window, &width, &height);

                    m_swapchain_extent = {
                        .width = std::ranges::clamp(
                            static_cast<std::uint32_t>(width),
                            surface_capabilities2_khr.surfaceCapabilities.minImageExtent.width,
                            surface_capabilities2_khr.surfaceCapabilities.maxImageExtent.width
                        ),
                        .height = std::ranges::clamp(
                            static_cast<std::uint32_t>(height),
                            surface_capabilities2_khr.surfaceCapabilities.minImageExtent.height,
                            surface_capabilities2_khr.surfaceCapabilities.maxImageExtent.height
                        ),
                    };

                    return surface_capabilities2_khr;
                }
            )
            .and_then(
                [this] [[nodiscard]] (
                    const vk::SurfaceCapabilities2KHR& surface_capabilities2_khr
                ) noexcept -> std::expected<SwapchainProperties, vk::Result> {
                    return m_physical_device
                        .getSurfacePresentModesKHR(*m_surface)
                        .transform(
                            [&surface_capabilities2_khr] [[nodiscard]] (
                                const std::vector<vk::PresentModeKHR>& present_modes
                            ) constexpr noexcept -> SwapchainProperties {
                                std::uint32_t min_image_count {
                                    std::ranges::max(static_cast<std::uint32_t>(3), surface_capabilities2_khr.surfaceCapabilities.minImageCount),
                                };
                                if (
                                    (0 != surface_capabilities2_khr.surfaceCapabilities.maxImageCount)
                                    && (surface_capabilities2_khr.surfaceCapabilities.maxImageCount < min_image_count)
                                ) {
                                    min_image_count = surface_capabilities2_khr.surfaceCapabilities.maxImageCount;
                                }

                                return SwapchainProperties {
                                    surface_capabilities2_khr, min_image_count,
                                    std::ranges::contains(present_modes, vk::PresentModeKHR::eMailbox)
                                        ? vk::PresentModeKHR::eMailbox
                                        : vk::PresentModeKHR::eFifo
                                };
                            }
                        );
                }
            )
            .and_then(
                [this] [[nodiscard]] (const SwapchainProperties& swapchain_properties) noexcept -> std::expected<void, vk::Result> {
                    const vk::SwapchainCreateInfoKHR swapchain_create_info {
                        .surface = *m_surface,
                        .minImageCount = std::get<std::uint32_t>(swapchain_properties),
                        .imageFormat = m_swapchain_surface_format2_khr.surfaceFormat.format,
                        .imageColorSpace = m_swapchain_surface_format2_khr.surfaceFormat.colorSpace,
                        .imageExtent = m_swapchain_extent,
                        .imageArrayLayers = 1,
                        .imageUsage = vk::ImageUsageFlagBits::eColorAttachment,
                        .imageSharingMode = vk::SharingMode::eExclusive,
                        .preTransform = std::get<vk::SurfaceCapabilities2KHR>(swapchain_properties).surfaceCapabilities.currentTransform,
                        .compositeAlpha = vk::CompositeAlphaFlagBitsKHR::eOpaque,
                        .presentMode = std::get<vk::PresentModeKHR>(swapchain_properties),
                        .clipped = vk::True,
                        .oldSwapchain = nullptr,
                    };

                    return m_device
                        .createSwapchainKHR(swapchain_create_info)
                        .transform(store_into(m_swapchain));
                }
            )
            .and_then(std::bind_front<&vk::raii::SwapchainKHR::getImages>(&m_swapchain))
            .transform(store_into(m_swapchain_images))
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto create_image_views() noexcept -> std::expected<void, ApplicationError>
    {
        vk::ImageViewCreateInfo image_view_create_info {
            .image = nullptr,
            .viewType = vk::ImageViewType::e2D,
            .format = m_swapchain_surface_format2_khr.surfaceFormat.format,
            .components = {
                .r = vk::ComponentSwizzle::eIdentity,
                .g = vk::ComponentSwizzle::eIdentity,
                .b = vk::ComponentSwizzle::eIdentity,
                .a = vk::ComponentSwizzle::eIdentity,
            },
            .subresourceRange = {
                .aspectMask = vk::ImageAspectFlagBits::eColor,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = 1,
            },
        };

        m_swapchain_image_views.reserve(m_swapchain_images.size());

        for (const vk::Image& image : m_swapchain_images) {
            image_view_create_info.image = image;
            if (std::expected<void, ApplicationError> result {
                    m_device
                        .createImageView(image_view_create_info)
                        .transform([this](vk::raii::ImageView&& image_view) noexcept -> void {
                            m_swapchain_image_views.emplace_back(std::move(image_view));
                        })
                        .transform_error(ApplicationError::to_error()),
                };
                !result.has_value()) {
                return result;
            }
        }

        return std::expected<void, ApplicationError> { std::in_place };
    }

    template <typename T>
        requires std::integral<T> && std::same_as<std::remove_cv_t<T>, T> && (!std::same_as<bool, T>)
    [[nodiscard]] static auto read_file(const std::filesystem::path& path) noexcept -> std::expected<std::vector<T>, ApplicationError>
    {
        using Vec = std::vector<T>;

        std::ifstream file { path, std::ios::ate | std::ios::binary };
        if (!file.is_open()) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileOpen };
        }

        const std::streamoff filesize_in_bytes { file.tellg() };
        if (filesize_in_bytes == -1) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileTellg };
        }

        if (
            !std::in_range<std::size_t>(filesize_in_bytes)
            || !std::in_range<std::streamsize>(filesize_in_bytes)
            || static_cast<std::size_t>(filesize_in_bytes) % sizeof(T) != 0
        ) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileSize };
        }

        file.seekg(0, std::ios::beg);
        if (!file.good()) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileSeekg };
        }

        const std::size_t element_count { static_cast<std::size_t>(filesize_in_bytes) / sizeof(T) };
        Vec buffer { };
        if (buffer.max_size() < element_count) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileSize };
        }
        buffer.resize(element_count);

        file.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(filesize_in_bytes)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
        if (!file.good()) {
            return std::expected<Vec, ApplicationError> { std::unexpect, Result::eErrorFileRead };
        }
        return std::expected<Vec, ApplicationError> { std::in_place, std::move(buffer) };
    }

    [[nodiscard]] auto create_graphics_pipeline() noexcept -> std::expected<void, ApplicationError>
    {
        static constexpr vk::PipelineLayoutCreateInfo PIPELINE_LAYOUT_INFO {
            .setLayoutCount = 0,
            .pSetLayouts = nullptr,
            .pushConstantRangeCount = 0,
            .pPushConstantRanges = nullptr,
        };

        const std::filesystem::path shader_path { "build/third-party/slang-module/shaders/shader.spv" };

        return m_device
            .createPipelineLayout(PIPELINE_LAYOUT_INFO)
            .transform(store_into(m_pipeline_layout))
            .transform_error(ApplicationError::to_error())
            .and_then(std::bind_front<&Application::read_file<std::uint32_t>>(shader_path))
            .and_then([this] [[nodiscard]] (const std::vector<std::uint32_t>& shader_source) noexcept -> std::expected<void, ApplicationError> {
                const vk::ShaderModuleCreateInfo shader_module_create_info {
                    .codeSize = shader_source.size() * sizeof(std::uint32_t),
                    .pCode = shader_source.data(),
                };

                const std::array<vk::PipelineShaderStageCreateInfo, 2> pipeline_shader_stage_create_info {
                    {
                        {
                            .pNext = &shader_module_create_info,
                            .stage = vk::ShaderStageFlagBits::eVertex,
                            .module = nullptr,
                            .pName = "vert_main",
                            .pSpecializationInfo = nullptr,
                        },
                        {
                            .pNext = &shader_module_create_info,
                            .stage = vk::ShaderStageFlagBits::eFragment,
                            .module = nullptr,
                            .pName = "frag_main",
                            .pSpecializationInfo = nullptr,
                        },
                    },
                };

                static constexpr vk::PipelineVertexInputStateCreateInfo PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO { };

                static constexpr vk::PipelineInputAssemblyStateCreateInfo PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO {
                    .topology = vk::PrimitiveTopology::eTriangleList,
                    .primitiveRestartEnable = vk::False,
                };

                static constexpr vk::PipelineViewportStateCreateInfo PIPELINE_VIEWPORT_STATE_CREATE_INFO {
                    .viewportCount = 1,
                    .scissorCount = 1,
                };

                static constexpr vk::PipelineRasterizationStateCreateInfo PIPELINE_RASTERIZATION_STATE_CREATE_INFO {
                    .depthClampEnable = vk::False,
                    .rasterizerDiscardEnable = vk::False,
                    .polygonMode = vk::PolygonMode::eFill,
                    .cullMode = vk::CullModeFlagBits::eBack,
                    .frontFace = vk::FrontFace::eClockwise,
                    .depthBiasEnable = vk::False,
                    .depthBiasConstantFactor = 0.0F,
                    .depthBiasClamp = 0.0F,
                    .depthBiasSlopeFactor = 0.0F,
                    .lineWidth = 1.0F,
                };

                static constexpr vk::PipelineMultisampleStateCreateInfo PIPELINE_MULTISAMPLE_STATE_CREATE_INFO {
                    .rasterizationSamples = vk::SampleCountFlagBits::e1,
                    .sampleShadingEnable = vk::False,
                    .minSampleShading = 1.0F,
                    .pSampleMask = nullptr,
                    .alphaToCoverageEnable = vk::False,
                    .alphaToOneEnable = vk::False,
                };

                static constexpr std::array<vk::PipelineColorBlendAttachmentState, 1> PIPELINE_COLOR_BLEND_ATTACHMENT_STATES {
                    {
                        {
                            .blendEnable = vk::False,
                            .srcColorBlendFactor = vk::BlendFactor::eSrcAlpha,
                            .dstColorBlendFactor = vk::BlendFactor::eOneMinusSrcAlpha,
                            .colorBlendOp = vk::BlendOp::eAdd,
                            .srcAlphaBlendFactor = vk::BlendFactor::eOne,
                            .dstAlphaBlendFactor = vk::BlendFactor::eZero,
                            .alphaBlendOp = vk::BlendOp::eAdd,
                            .colorWriteMask = vk::ColorComponentFlagBits::eR | vk::ColorComponentFlagBits::eG | vk::ColorComponentFlagBits::eB | vk::ColorComponentFlagBits::eA,
                        },
                    },
                };

                static constexpr vk::PipelineColorBlendStateCreateInfo PIPELINE_COLOR_BLEND_STATE_CREATE_INFO {
                    .logicOpEnable = vk::False,
                    .logicOp = vk::LogicOp::eCopy,
                    .attachmentCount = static_cast<std::uint32_t>(PIPELINE_COLOR_BLEND_ATTACHMENT_STATES.size()),
                    .pAttachments = PIPELINE_COLOR_BLEND_ATTACHMENT_STATES.data(),
                    .blendConstants = { { 0.0F, 0.0F, 0.0F, 0.0F } },
                };

                static constexpr std::array<vk::DynamicState, 2> DYNAMIC_STATES {
                    vk::DynamicState::eViewport,
                    vk::DynamicState::eScissor,
                };

                static constexpr vk::PipelineDynamicStateCreateInfo PIPELINE_DYNAMIC_STATE_CREATE_INFO {
                    .dynamicStateCount = static_cast<std::uint32_t>(DYNAMIC_STATES.size()),
                    .pDynamicStates = DYNAMIC_STATES.data(),
                };

                const vk::StructureChain<
                    vk::GraphicsPipelineCreateInfo,
                    vk::PipelineRenderingCreateInfo
                >
                    pipeline_create_info_chain {
                        {
                            .stageCount = static_cast<std::uint32_t>(pipeline_shader_stage_create_info.size()),
                            .pStages = pipeline_shader_stage_create_info.data(),
                            .pVertexInputState = &PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
                            .pInputAssemblyState = &PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
                            .pTessellationState = nullptr,
                            .pViewportState = &PIPELINE_VIEWPORT_STATE_CREATE_INFO,
                            .pRasterizationState = &PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
                            .pMultisampleState = &PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
                            .pDepthStencilState = nullptr,
                            .pColorBlendState = &PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
                            .pDynamicState = &PIPELINE_DYNAMIC_STATE_CREATE_INFO,
                            .layout = *m_pipeline_layout,
                            .renderPass = nullptr,
                            .subpass = 0,
                            .basePipelineHandle = nullptr,
                            .basePipelineIndex = -1,
                        },
                        {
                            .viewMask = 0,
                            .colorAttachmentCount = 1,
                            .pColorAttachmentFormats = &m_swapchain_surface_format2_khr.surfaceFormat.format,
                            .depthAttachmentFormat = vk::Format::eUndefined,
                            .stencilAttachmentFormat = vk::Format::eUndefined,
                        },
                    };

                return m_device
                    .createGraphicsPipeline(nullptr, pipeline_create_info_chain.get<vk::GraphicsPipelineCreateInfo>())
                    .transform(store_into(m_graphics_pipeline))
                    .transform_error(ApplicationError::to_error());
            });
    }

    [[nodiscard]] auto create_command_pool() noexcept -> std::expected<void, ApplicationError>
    {
        const vk::CommandPoolCreateInfo command_pool_create_info {
            .flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer,
            .queueFamilyIndex = m_queue_family_index,
        };

        return m_device
            .createCommandPool(command_pool_create_info)
            .transform(store_into(m_command_pool))
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto allocate_command_buffers() noexcept -> std::expected<void, ApplicationError>
    {
        const vk::CommandBufferAllocateInfo command_buffer_allocate_info {
            .commandPool = *m_command_pool,
            .level = vk::CommandBufferLevel::ePrimary,
            .commandBufferCount = static_cast<std::uint32_t>(MAX_FRAMES_IN_FLIGHT),
        };

        return m_device
            .allocateCommandBuffers(command_buffer_allocate_info)
            .transform(store_into(m_command_buffers))
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto create_synchronization_objects() noexcept -> std::expected<void, ApplicationError>
    {
        for (const auto _ : std::views::indices(std::ranges::size(m_swapchain_images))) {
            static constexpr vk::SemaphoreCreateInfo SEMAPHORE_CREATE_INFO_RENDER_FINISHED_SEMAPHORE { };
            if (
                std::expected<void, ApplicationError> result {
                    m_device
                        .createSemaphore(SEMAPHORE_CREATE_INFO_RENDER_FINISHED_SEMAPHORE)
                        .transform([this](vk::raii::Semaphore&& semaphore) noexcept -> void {
                            m_render_finished_semaphores.emplace_back(std::move(semaphore));
                        })
                        .transform_error(ApplicationError::to_error()),
                };
                !result.has_value()
            ) {
                return result;
            }
        }

        for (const auto _ : std::views::indices(MAX_FRAMES_IN_FLIGHT)) {
            static constexpr vk::SemaphoreCreateInfo SEMAPHORE_CREATE_INFO_PRESENT_COMPLETE_SEMAPHORE { };
            if (
                std::expected<void, ApplicationError> result {
                    m_device
                        .createSemaphore(SEMAPHORE_CREATE_INFO_PRESENT_COMPLETE_SEMAPHORE)
                        .transform([this](vk::raii::Semaphore&& semaphore) noexcept -> void {
                            m_present_complete_semaphores.emplace_back(std::move(semaphore));
                        })
                        .transform_error(ApplicationError::to_error()),
                };
                !result.has_value()
            ) {
                return result;
            }

            static constexpr vk::FenceCreateInfo FENCE_CREATE_INFO {
                .flags = vk::FenceCreateFlagBits::eSignaled,
            };
            if (
                std::expected<void, ApplicationError> result {
                    m_device
                        .createFence(FENCE_CREATE_INFO)
                        .transform([this](vk::raii::Fence&& fence) noexcept -> void {
                            m_in_flight_fences.emplace_back(std::move(fence));
                        })
                        .transform_error(ApplicationError::to_error()),
                };
                !result.has_value()
            ) {
                return result;
            }
        }

        return std::expected<void, ApplicationError> { std::in_place };
    }

    auto transition_image_layout(
        vk::PipelineStageFlags2 src_stage_mask,
        vk::AccessFlags2 src_access_mask,
        vk::PipelineStageFlags2 dst_stage_mask,
        vk::AccessFlags2 dst_access_mask,
        vk::ImageLayout old_layout,
        vk::ImageLayout new_layout,
        std::uint32_t image_index
    ) noexcept -> void
    {
        const std::array<vk::ImageMemoryBarrier2, 1> image_memory_barriers2 {
            {
                {
                    .srcStageMask = src_stage_mask,
                    .srcAccessMask = src_access_mask,
                    .dstStageMask = dst_stage_mask,
                    .dstAccessMask = dst_access_mask,
                    .oldLayout = old_layout,
                    .newLayout = new_layout,
                    .srcQueueFamilyIndex = vk::QueueFamilyIgnored,
                    .dstQueueFamilyIndex = vk::QueueFamilyIgnored,
                    .image = m_swap_chain_images.at(image_index),
                    .subresourceRange = {
                        .aspectMask = vk::ImageAspectFlagBits::eColor,
                        .baseMipLevel = 0,
                        .levelCount = 1,
                        .baseArrayLayer = 0,
                        .layerCount = 1,
                    },
                },
            },
        };

        const vk::DependencyInfo dependency_info {
            .memoryBarrierCount = 0,
            .pMemoryBarriers = nullptr,
            .bufferMemoryBarrierCount = 0,
            .pBufferMemoryBarriers = nullptr,
            .imageMemoryBarrierCount = static_cast<std::uint32_t>(image_memory_barriers2.size()),
            .pImageMemoryBarriers = image_memory_barriers2.data(),
        };

        m_command_buffers.at(0).pipelineBarrier2(dependency_info);
    }

    // TODO: puszek_997 - fix image_index capture
    [[nodiscard]] auto record_command_buffer(std::uint32_t image_index) -> std::expected<void, ApplicationError>
    {
        static constexpr vk::CommandBufferBeginInfo COMMAND_BUFFER_BEGIN_INFO {
            .pInheritanceInfo = nullptr,
        };

        return m_command_buffers.at(0)
            .begin(COMMAND_BUFFER_BEGIN_INFO)
            .and_then([this, &image_index] [[nodiscard]] noexcept -> std::expected<void, vk::Result> {
                transition_image_layout(
                    vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    { },
                    vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    vk::AccessFlagBits2::eColorAttachmentWrite,
                    vk::ImageLayout::eUndefined,
                    vk::ImageLayout::eColorAttachmentOptimal,
                    image_index
                );

                const vk::RenderingAttachmentInfo rendering_attachment_info {
                    .imageView = *m_swap_chain_image_views.at(image_index),
                    .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
                    .resolveMode = vk::ResolveModeFlagBits::eNone,
                    .resolveImageView = { },
                    .resolveImageLayout = vk::ImageLayout::eUndefined,
                    .loadOp = vk::AttachmentLoadOp::eClear,
                    .storeOp = vk::AttachmentStoreOp::eStore,
                    .clearValue = {
                        .color = {
                            .float32 = { { 0.0F, 0.0F, 0.0F, 1.0F } },
                        },
                    },
                };

                const vk::RenderingInfo rendering_info {
                    .renderArea = {
                        .offset = {
                            .x = 0,
                            .y = 0,
                        },
                        .extent = m_swap_chain_extent,
                    },
                    .layerCount = 1,
                    .viewMask = 0,
                    .colorAttachmentCount = 1,
                    .pColorAttachments = &rendering_attachment_info,
                    .pDepthAttachment = nullptr,
                    .pStencilAttachment = nullptr,
                };

                m_command_buffers.at(0).beginRendering(rendering_info);
                m_command_buffers.at(0).bindPipeline(vk::PipelineBindPoint::eGraphics, m_graphics_pipeline);
                m_command_buffers.at(0).setViewport(
                    0,
                    {
                        {
                            .x = 0.0F,
                            .y = 0.0F,
                            .width = static_cast<float>(m_swap_chain_extent.width),
                            .height = static_cast<float>(m_swap_chain_extent.height),
                            .minDepth = 0.0F,
                            .maxDepth = 1.0F,
                        },
                    }
                );
                m_command_buffers.at(0).setScissor(
                    0,
                    {
                        {
                            .offset = {
                                .x = 0,
                                .y = 0,
                            },
                            .extent = m_swap_chain_extent,
                        },
                    }
                );
                m_command_buffers.at(0).draw(3, 1, 0, 0);
                m_command_buffers.at(0).endRendering();

                transition_image_layout(
                    vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    vk::AccessFlagBits2::eColorAttachmentWrite,
                    vk::PipelineStageFlagBits2::eBottomOfPipe,
                    { },
                    vk::ImageLayout::eColorAttachmentOptimal,
                    vk::ImageLayout::ePresentSrcKHR,
                    image_index
                );

                return m_command_buffers.at(0).end();
            })
            .transform_error(ApplicationError::to_error());
    }

    [[nodiscard]] auto draw_frame() noexcept -> std::expected<void, ApplicationError>
    {
        if (vk::Result result {
                m_device.waitForFences(
                    *m_in_flight_fences[m_frame_index],
                    vk::True,
                    std::numeric_limits<std::uint64_t>::max()
                ),
            };
            result != vk::Result::eSuccess) {
            return std::expected<void, ApplicationError> { std::unexpect, result };
        }

        const auto [acquire_next_image_result, image_index] {
            m_swapchain.acquireNextImage(
                std::numeric_limits<std::uint64_t>::max(),
                m_present_complete_semaphores[m_frame_index],
                nullptr
            ),
        };

        if (acquire_next_image_result == vk::Result::eErrorOutOfDateKHR) {
            return recreate_swapchain();
        }

        if (acquire_next_image_result != vk::Result::eSuccess && acquire_next_image_result != vk::Result::eSuboptimalKHR) {
            return std::expected<void, ApplicationError> { std::unexpect, acquire_next_image_result };
        }

        static constexpr vk::CommandBufferResetFlags COMMAND_BUFFER_RESET_FLAGS { };
        const std::array<vk::SemaphoreSubmitInfo, 1> wait_semaphore_submit_infos {
            {
                {
                    .semaphore = *m_present_complete_semaphores[m_frame_index],
                    .value = 0,
                    .stageMask = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                    .deviceIndex = 0,
                },
            },
        };
        const std::array<vk::CommandBufferSubmitInfo, 1> command_buffer_infos {
            {
                {
                    .commandBuffer = *m_command_buffers[m_frame_index],
                    .deviceMask = 0,
                },
            },
        };
        const std::array<vk::SemaphoreSubmitInfo, 1> signal_semaphore_submit_infos {
            {
                {
                    .semaphore = *m_render_finished_semaphores[image_index],
                    .value = 0,
                    .stageMask = vk::PipelineStageFlagBits2::eAllCommands,
                    .deviceIndex = 0,
                },
            },
        };
        const vk::SubmitInfo2 submit_info2 {
            .waitSemaphoreInfoCount = static_cast<std::uint32_t>(wait_semaphore_submit_infos.size()),
            .pWaitSemaphoreInfos = wait_semaphore_submit_infos.data(),
            .commandBufferInfoCount = static_cast<std::uint32_t>(command_buffer_infos.size()),
            .pCommandBufferInfos = command_buffer_infos.data(),
            .signalSemaphoreInfoCount = static_cast<std::uint32_t>(signal_semaphore_submit_infos.size()),
            .pSignalSemaphoreInfos = signal_semaphore_submit_infos.data(),
        };

        const vk::PresentInfoKHR present_info_khr {
            .waitSemaphoreCount = 1,
            .pWaitSemaphores = &*m_render_finished_semaphores[image_index],
            .swapchainCount = 1,
            .pSwapchains = &*m_swapchain,
            .pImageIndices = &image_index,
        };

        return m_device
            .resetFences(*m_in_flight_fences[m_frame_index])
            .and_then(std::bind_front<&vk::raii::CommandBuffer::reset>(&m_command_buffers[m_frame_index], COMMAND_BUFFER_RESET_FLAGS))
            .and_then(std::bind_front<&Application::record_command_buffer>(this, image_index))
            .and_then(std::bind_front<&vk::raii::Queue::submit2>(&m_queue, submit_info2, *m_in_flight_fences[m_frame_index]))
            .transform_error(ApplicationError::to_error())
            .and_then([this, &present_info_khr] [[nodiscard]] noexcept -> std::expected<void, ApplicationError> {
                const vk::Result result { m_queue.presentKHR(present_info_khr) };

                if (
                    result == vk::Result::eSuboptimalKHR
                    || result == vk::Result::eErrorOutOfDateKHR
                    || (result == vk::Result::eSuccess && m_framebuffer_resized)
                ) {
                    m_framebuffer_resized = false;
                    return recreate_swapchain();
                }

                if (result == vk::Result::eSuccess) {
                    return std::expected<void, ApplicationError> { std::in_place };
                }

                return std::expected<void, ApplicationError> { std::unexpect, result };
            })
            .transform([this] noexcept -> void {
                m_frame_index = (m_frame_index + 1) % MAX_FRAMES_IN_FLIGHT;
            });
    }
    }

    GLFWwindow* m_window { nullptr };
    vk::raii::Context m_context;
    vk::raii::Instance m_instance { nullptr };
    vk::raii::SurfaceKHR m_surface { nullptr };
    vk::raii::PhysicalDevice m_physical_device { nullptr };

    vk::raii::Device m_device { nullptr };
    vk::raii::Queue m_queue { nullptr };

    vk::SurfaceFormat2KHR m_swapchain_surface_format2_khr { };
    vk::Extent2D m_swapchain_extent { };
    vk::raii::SwapchainKHR m_swapchain { nullptr };
    std::vector<vk::Image> m_swapchain_images;
    std::vector<vk::raii::ImageView> m_swapchain_image_views;

    vk::raii::PipelineLayout m_pipeline_layout { nullptr };
    vk::raii::Pipeline m_graphics_pipeline { nullptr };

    vk::raii::CommandPool m_command_pool { nullptr };
    std::vector<vk::raii::CommandBuffer> m_command_buffers;

    std::vector<vk::raii::Semaphore> m_render_finished_semaphores;
    std::vector<vk::raii::Semaphore> m_present_complete_semaphores;
    std::vector<vk::raii::Fence> m_in_flight_fences;

    std::size_t m_frame_index { 0 };
    std::uint32_t m_queue_family_index { 0 };
    bool m_valid { false };
    bool m_framebuffer_resized { false };
    [[maybe_unused]] std::array<std::byte, 2> m_padding { };
};

auto main() -> std::int32_t
{
    Application application { };
    if (application.valid()) {
        application.run();
    }

    return EXIT_SUCCESS;
}
