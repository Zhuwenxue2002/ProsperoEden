// Included in RendererVulkan::Composite for MihawkGen and PE LSFG 4.
#ifdef HAS_MIHAWKGEN
    bool pe_generated_present = false;
    if (Eden::MihawkGenBridge::route.load() == Eden::MihawkGenBridge::Route::Fixed &&
        frame->storage_view && present_manager.MaxExtraFrames() > 0) {
        const VkExtent2D extent{frame->width, frame->height};
        const VkFormat format = swapchain.GetImageViewFormat();
        if (mihawk_extent.width != extent.width || mihawk_extent.height != extent.height ||
            mihawk_format != format) {
            if (mihawk_format != VK_FORMAT_UNDEFINED) {
                // Drain queued captures before replacing their context, view and image.
                scheduler.Finish();
                mihawkgen_.Destroy();
                mihawk_history_view = vk::ImageView{};
                mihawk_history = vk::Image{};
            }
            mihawk_extent = extent;
            mihawk_format = format;
            mihawk_warm = false;
            Eden::MihawkGen::Config cfg{};
            cfg.gipa = vkGetInstanceProcAddr;
            cfg.instance = *instance;
            cfg.device = *device.GetLogical();
            cfg.physical_device = device.GetPhysical();
            cfg.width = extent.width;
            cfg.height = extent.height;
            cfg.slots = static_cast<uint32_t>(present_manager.MaxExtraFrames() + 1);
            cfg.output_format = VK_FORMAT_R8G8B8A8_UNORM;
            cfg.graphics_family = device.GetGraphicsFamily();
            cfg.timing = Eden::MihawkGenBridge::timing;
            cfg.lsfg4 = Eden::MihawkGenBridge::resources;
            if (cfg.lsfg4 && !device.IsFloat16Supported()) {
                Eden::Report("framegen", "LSFG 4: float16 unavailable, presenting original frames");
            } else if (!mihawkgen_.Create(cfg) ||
                       (!cfg.lsfg4 && !mihawkgen_.LoadWeightsFromFile(Eden::MihawkGenBridge::weights_path.c_str()))) {
                mihawkgen_.Destroy();
                Eden::Report("framegen", "Fixed 2x: initialization failed, presenting original frames");
            }
        }
        // No history allocation while the compiler is running, after a failed
        // build, or until the display can fit a second present.
        bool capture = mihawkgen_.ShouldCapture(Eden::Display::CurrentCompositeStamp());
        if (capture && !mihawk_history_view) {
            try {
                mihawk_history = memory_allocator.CreateImage({
                    .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
                    .imageType = VK_IMAGE_TYPE_2D,
                    .format = format,
                    .extent = {extent.width, extent.height, 1},
                    .mipLevels = 1,
                    .arrayLayers = 1,
                    .samples = VK_SAMPLE_COUNT_1_BIT,
                    .tiling = VK_IMAGE_TILING_OPTIMAL,
                    .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                    .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
                    .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
                });
                mihawk_history_view = CreateWrappedImageView(device, mihawk_history, format);
                if (!Eden::MihawkGenBridge::resources) Eden::Report("framegen", "MihawkGen: ready, fixed 2x");
            } catch (const vk::Exception& error) {
                if (error.GetResult() != VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                    error.GetResult() != VK_ERROR_OUT_OF_HOST_MEMORY) {
                    throw;
                }
                mihawk_history = vk::Image{};
                mihawkgen_.Destroy();
                capture = false;
                Eden::Report("framegen", "Fixed 2x: no memory for history, presenting original frames");
            }
        }
        if (!capture) {
            mihawk_warm = false;
        } else {
            Eden::MihawkGen::Work work{};
            work.extent = extent;
            work.history = {*mihawk_history, *mihawk_history_view};
            work.current = {*frame->image, *frame->image_view};
            work.raw_current = *frame->storage_view;
            Frame* generated = nullptr;
            if (mihawk_warm) {
                // All slots share the same storage capability. PrepareFrame requests a storage view.
                generated = present_manager.GetRenderFrame();
                blit_swapchain.PrepareFrame(device, generated, render_window.GetFramebufferLayout());
                work.output = {*generated->image, *generated->storage_view};
                work.slot = generated->index;
                if (Eden::MihawkGenBridge::resources) {
                    // Same renderer-thread snapshot and pixel rounding as vulkan_hud_draw.inc.
                    const auto hud = Eden::GetVulkanHud();
                    if (hud.width && !Eden::HudLoading(hud)) {
                        const auto units = [extent](uint32_t n) { return n * extent.height / 1080u; };
                        const auto scale = (hud.loading & Eden::kHudSizeMask) >> Eden::kHudSizeShift;
                        const auto height = static_cast<uint32_t>(Eden::kHudBoxUnits) * scale / 2u;
                        if (units(hud.x + hud.width) <= extent.width && units(hud.y + height) <= extent.height) {
                            work.overlay = {{static_cast<int32_t>(units(hud.x)), static_cast<int32_t>(units(hud.y))},
                                            {units(hud.width), units(height)}};
                        }
                    }
                }
            }
            scheduler.RequestOutsideRenderPassOperationContext();
            scheduler.Record([this, work](vk::CommandBuffer cmdbuf) {
                mihawkgen_.RecordFrame(*cmdbuf, work);
            });
            mihawk_warm = true;
            if (generated) {
                scheduler.Flush(*generated->render_ready);
                present_manager.Present(generated);
                pe_generated_present = true;
                Eden::CountPresentedFrame();
            }
        }
    } else {
        mihawk_warm = false;
    }
    if (Eden::MihawkGenBridge::resources) {
        mihawkgen_.TraceLsfg4(!!frame->storage_view, present_manager.MaxExtraFrames() > 0,
                              pe_generated_present);
    }
#endif
