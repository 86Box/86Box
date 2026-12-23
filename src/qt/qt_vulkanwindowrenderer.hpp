#ifndef VULKANWINDOWRENDERER_HPP
#define VULKANWINDOWRENDERER_HPP

#include <QWindow>
#include <QVulkanWindow>
#include <QTimer>
#include <QPointer>
#include <QMessageBox>

#include <vector>
#include <tuple>

#if QT_CONFIG(vulkan)
#    if defined(__clang__)
#    pragma clang diagnostic ignored "-Wnullability-completeness"
#    pragma clang diagnostic ignored "-Wunused-private-field"
#    endif
#    if defined(__GNUC__)
#    pragma GCC diagnostic push
#    pragma GCC diagnostic ignored "-Wunused-variable"
#    endif
// Static Qt builds can link a second VMA implementation from QtGui.
#    define VMA_NAMESPACE vma86box
#    include "vk_mem_alloc.h"
#    undef VMA_NAMESPACE
#    if defined(__GNUC__)
#    pragma GCC diagnostic pop
#    endif
#    include "qt_renderercommon.hpp"
#    include <vulkan/vulkan.h>
#    include "imgui_impl_vulkan.h"
#    ifdef LIBRA_RUNTIME_VULKAN
#       include "librashader.h"
#    endif

#    ifdef LIBRA_RUNTIME_VULKAN
class VulkanShaderChain
{
public:
    libra_vk_filter_chain_t chain;
    VkImage next_image_chain;
    vma86box::VmaAllocation next_image_alloc;
};

#   endif

class VulkanWindowRenderer : public QWindow, public RendererCommon {
    Q_OBJECT
public:
    VulkanWindowRenderer(QWidget *parent, monitor_t *monitor);
    ~VulkanWindowRenderer();
    void finalize() override final;

    bool     hasOptions() const override { return true; }
    QDialog *getOptions(QWidget *parent) override;
    bool     reloadRendererOption() override { return true; }
public slots:
    void onBlit(int buf_idx, int x, int y, int w, int h);
signals:
    void rendererInitialized();
    void errorInitializing();

protected:
    virtual std::vector<std::tuple<uint8_t *, std::atomic_flag *>> getBuffers() override;
    void                                                           resizeEvent(QResizeEvent *) override;
    bool                                                           event(QEvent *) override;
    uint32_t                                                       getBytesPerRow() override;

    void exposeEvent(QExposeEvent *event) override;

private:
    uint8_t* mappedPtr = nullptr;
    uint32_t imagePitch = 0;

    bool isInitialized = 0, isFinalized = 0;
    void initialize();

    void cleanupSwapchain();
    void recreateSwapchain();
    void                  showSwapchainError(const QString &message);
    QPointer<QMessageBox> swapchainErrorBox;

    bool isPhysicalDeviceUsable(VkPhysicalDevice& phys_dev);

#   ifdef LIBRA_RUNTIME_VULKAN
    void cleanupShaderSrcImages();
    void recreateShaderSrcImages();
#   endif

    int present_queue = -1, gfx_queue = -1;

    uint32_t swapchain_image_index = 0;
    uint32_t current_frame = 0;
    uint32_t current_frame_shader = 0;
    
    // Renderer stuff.
    VkSurfaceKHR window_surface = nullptr;
    VkPhysicalDevice phys_device = nullptr;
    VkDevice logi_device = nullptr;
    VkSwapchainKHR dev_swapchain = nullptr;
    bool swapchainComplete = false;
    VkCommandPool commandPool = nullptr;
    VkQueue gfx_queue_o = nullptr;

    std::vector<VkImage> swapchainImageScreenshots;
    std::vector<std::pair<void*, uint32_t>> swapchainImageScreenshotMappedPtrs;
    std::vector<vma86box::VmaAllocation> swapchainImageScreenshotAllocations;

    std::vector<VkImage> swapchainImages;
    std::vector<VkImageView> swapchainImageViews;
    std::vector<bool> swapchainImageTransitioned;
    std::vector<VkSemaphore> renderFinishedSemaphores;
    std::vector<VkSemaphore> presentSemaphores;
    std::vector<VkFence> presentFences;
    std::vector<VkCommandBuffer> cmdBuffers;
#    ifdef LIBRA_RUNTIME_VULKAN
    std::vector<VkImage> shaderSrcImages;
    std::vector<bool> shaderSrcImageTransitioned;
    std::vector<vma86box::VmaAllocation> shaderSrcImageAllocations;
    std::vector<std::vector<VulkanShaderChain>> shaderFilterChains;

    std::vector<libra_vk_filter_chain_t> shaderLibraFilterChains;
#   endif

    // Stuff to use.
    VkImage src_image = nullptr;
    // Optimal copy of src_image to blit from, on devices that can't blit from linear images.
    VkImage blit_src_image = nullptr;
    vma86box::VmaAllocation blit_src_allocation = nullptr;

    // Host memory that the picture is copied to for the video recorder.
    VkBuffer                record_buffer     = nullptr;
    vma86box::VmaAllocation record_allocation = nullptr;
    void                   *record_mapped     = nullptr;
    VkDeviceSize            record_size       = 0;

    bool prepareRecordBuffer(const QSize &size);
    void destroyRecordBuffer();
    void copyForRecording(VkCommandBuffer cmd, const QRect &rect);

    int cur_video_filter_method = -1;

    QVulkanDeviceFunctions* m_devFuncs;

    void updateOptions();

    QTimer *renderTimer = nullptr;
    QTimer *osdRenderTimer = nullptr;
    bool was_osd_visible = false;

    vma86box::VmaAllocator allocator;
    vma86box::VmaAllocation img_allocation;

    PFN_vkGetPhysicalDeviceFeatures2KHR fn_vkGetPhysicalDeviceFeatures2KHR = nullptr;

    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR fn_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR fn_vkGetPhysicalDeviceSurfaceFormatsKHR = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR fn_vkGetPhysicalDeviceSurfacePresentModesKHR = nullptr;

    PFN_vkCreateSwapchainKHR fn_vkCreateSwapchainKHR = nullptr;
    PFN_vkDestroySwapchainKHR fn_vkDestroySwapchainKHR = nullptr;
    PFN_vkGetSwapchainImagesKHR fn_vkGetSwapchainImagesKHR = nullptr;
    PFN_vkAcquireNextImageKHR fn_vkAcquireNextImageKHR = nullptr;
    PFN_vkQueuePresentKHR fn_vkQueuePresentKHR = nullptr;

    PFN_vkCmdBeginRenderingKHR fn_vkCmdBeginRendering = nullptr;
    PFN_vkCmdEndRenderingKHR fn_vkCmdEndRendering = nullptr;

    VkExtent2D curExtent;

    ImGui_ImplVulkan_InitInfo init_info{};
    
    VkFormat colorAttachmentFormat = VK_FORMAT_B8G8R8A8_UNORM;

    bool imageLayoutTransitioned = false;

    bool initialization_in_progress = false;

    QRect prev_source;

private slots:
    void render();
};

class vulkan_init_error : public std::runtime_error {
public:
    vulkan_init_error(const QString &what)
        : std::runtime_error(what.toStdString())
    {
    }
};

#endif // QT_CONFIG(vulkan)

#endif // VULKANWINDOWRENDERER_HPP
