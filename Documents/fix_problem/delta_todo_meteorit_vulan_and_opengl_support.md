# DeltaOS / Meteorit: полная поддержка Vulkan API и OpenGL 2.1 / 3.3 / 4.6

Этот документ — дорожная карта (чек-лист планируемых работ) по развитию
графических API в DeltaOS: от упрощённого OpenGL 1.1 к современным OpenGL
(2.1, 3.3, 4.6) и Vulkan. Он нужен как ориентир для разработчиков: каждый
пункт `[ ]` — отдельная задача с перечнем функций и тестов.

**Короткий словарь:** **API** — программный интерфейс, через который
приложение обращается к графической подсистеме; **OpenGL** — старый
кроссплатформенный графический API; **Vulkan** — современный
низкоуровневый графический API; **GLSL** — язык шейдеров (небольших
программ для видеокарты) для OpenGL; **SPIR-V** — бинарный формат таких
программ для Vulkan; **ABI** — двоичный интерфейс совместимости;
**WSI** (Window System Integration) — часть Vulkan для показа изображения
в окне; **CTS** — набор официальных тестов совместимости Vulkan; **SSBO** —
буфер хранения шейдера; **DSA** — прямой доступ к объектам OpenGL без
привязки к контексту.

Статус: план внедрения. Текущий стек: OpenGL 1.1 fixed-function (`system/meteorit/src/dgl.c`),
внутренний Vulkan-каркас `met_vk_*` (`system/meteorit/include/meteorit/vulkan.h`),
`compute.c` — заглушка над `DeltaMemObject`/`cmd_queue`.

## 0. Общие требования
- [ ] Единый ABI-слой загрузки: `libGL`/`libvulkan` + `vkGetInstanceProcAddr`/`vkGetDeviceProcAddr`, `glGetString`, версии контекста.
- [ ] Публичные заголовки: OpenGL 2.1/3.3/4.6 (`GL/gl.h`, `GL/glext.h`), Vulkan 1.0–1.4 (`vulkan/vulkan.h`, `vulkan/vulkan_core.h`).
- [ ] Матрица возможностей и честные `GL_VERSION`/`GL_SHADING_LANGUAGE_VERSION`/`VkPhysicalDeviceProperties`; без рекламы неподдержанного.
- [ ] Общий shader-компилятор/интерпретатор: GLSL 1.20/3.30/4.60 и загрузчик SPIR-V.
- [ ] Общий GPU-ресурсный слой (буферы, текстуры, samplers, fences) поверх `DeltaMemObject`/DRM BO.
- [ ] Тесты: host-эталоны, QEMU/VirtualBox, golden-image, отрицательные/валидационные тесты, Vulkan CTS-подмножество.

## 1. OpenGL 2.1 (полный core)
- [ ] Контекст/профиль 2.1, `glGetString(GL_SHADING_LANGUAGE_VERSION)`, `glGetIntegerv(GL_MAJOR_VERSION/GL_MINOR_VERSION)`.
- [ ] GLSL 1.20: лексер/парсер/AST/семантика, встроенные функции, uniforms/attributes/varyings, `gl_Position`, `gl_FragColor`, `gl_FragData`, `varying`, `const`, `uniform`, матрицы/векторы/swizzle.
- [ ] Программируемый pipeline: vertex/fragment shader objects, `glCreateShader`, `glShaderSource`, `glCompileShader`, `glGetShaderInfoLog`, `glCreateProgram`, `glAttachShader`, `glLinkProgram`, `glUseProgram`.
- [ ] Uniform/attribute API: `glGetUniformLocation`, `glUniform*`, `glGetAttribLocation`, `glEnableVertexAttribArray`, `glVertexAttribPointer`, `glBindAttribLocation`.
- [ ] VBO/IBO: `glGenBuffers`, `glBindBuffer`, `glBufferData`, `glBufferSubData`, `glDeleteBuffers`, `glMapBuffer`, `glUnmapBuffer`.
- [ ] VAO/MRT/FBO: `glGenFramebuffers`, `glBindFramebuffer`, `glFramebufferTexture2D`, `glFramebufferRenderbuffer`, `glRenderbufferStorage`, `glCheckFramebufferStatus`, `glDrawBuffers`.
- [ ] Текстуры: 3D/cubemap/rect, `glTexImage3D`, `glGenerateMipmap`, wrap/filter, mip levels, point sprites, `glDrawRangeElements`, occlusion queries, vertex arrays.
- [ ] Состояние: `glStencil*`, `glBlendFuncSeparate`, `glColorMask`, `glDepthMask`, `glScissor`, `glPolygonOffset`, `glPointSize`, `glLineWidth`.
- [ ] Расширения совместимости: `GL_EXT_bgra`, `GL_EXT_copy_texture`, `GL_EXT_framebuffer_object`, `GL_ARB_vertex_buffer_object`.
- [ ] Тесты: шейдерный треугольник/текстурированный куб, FBO-рендер, VBO/VAO, 3D-текстуры, mipmaps.

## 2. OpenGL 3.3 Core
- [ ] Core profile: запрет deprecated fixed-function, mandatory VAO, `GL_CONTEXT_PROFILE_MASK`.
- [ ] GLSL 3.30: `in/out`, `layout(location=)`, uniform blocks, `texture()`, `uint`, bit operations, integer varyings, `gl_VertexID`, `gl_InstanceID`.
- [ ] Geometry shaders: `GL_GEOMETRY_SHADER`, `EmitVertex`, `EndPrimitive`, `glProgramParameteri(GL_GEOMETRY_* )`.
- [ ] Transform feedback: `glBeginTransformFeedback`, `glBindBufferBase`, `glGenTransformFeedbacks`, `glTransformFeedbackVaryings`.
- [ ] Instancing: `glDrawArraysInstanced`, `glDrawElementsInstanced`, `glVertexAttribDivisor`.
- [ ] Texture arrays, sampler objects (`glGenSamplers`/`glBindSampler`), MRT + `glDrawBuffers`.
- [ ] Uniform Buffer Objects: `glGetUniformBlockIndex`, `glUniformBlockBinding`, `glBindBufferRange`, `std140` layout.
- [ ] Floating-point/texture integer formats, `GL_ARB_texture_storage`, `GL_ARB_sync` (`glFenceSync`, `glClientWaitSync`).
- [ ] `glGetStringi`, `glGetIntegerv` для лимитов 3.3, `glClearBuffer*`.
- [ ] Тесты: instanced particles, geometry shader, transform feedback, MRT FBO, texture array, UBO.

## 3. OpenGL 4.6 (полный core)
- [ ] GLSL 4.60: `layout(binding=)`, SSBO, atomic operations, `imageLoad/Store`, explicit locations, `subroutine` (опционально), double precision.
- [ ] Compute shaders: `glDispatchCompute`, `glDispatchComputeIndirect`, `glMemoryBarrier`, shared memory, work groups, atomics, `glGetProgramStageiv`.
- [ ] Tessellation: tessellation control/evaluation shaders, patch primitives, `glPatchParameteri`, per-patch outputs.
- [ ] Shader Storage Buffers/Atomic Counters: `glShaderStorageBlockBinding`, `glBindBufferBase/Range`, `GL_SHADER_STORAGE_BUFFER`.
- [ ] Indirect draw: `glDrawArraysIndirect`, `glDrawElementsIndirect`, `GL_DRAW_INDIRECT_BUFFER`, `glMultiDraw*Indirect`.
- [ ] Immutable storage: `glTexStorage1D/2D/3D`, `glBufferStorage`, `glTextureStorage*`, `glBindTextureUnit`.
- [ ] Direct State Access (DSA): `glCreateBuffers/Textures/Framebuffers/Samplers`, `glNamedBuffer*`, `glTexture*`, `glNamedFramebuffer*`.
- [ ] Robustness: `glGetGraphicsResetStatus`, контекстные потери, `GL_KHR_robustness`; `glDebugMessageCallback` (`GL_KHR_debug`).
- [ ] Pipeline statistics, queries (`GL_SAMPLES_PASSED`, `GL_TIME_ELAPSED`, compute invocations), `glQueryBufferObjecti64v`.
- [ ] Программный rasterizer: compute massiv, tessellation, SSBO/image, DSA, indirect; проверка на эталонах.
- [ ] Расширения 4.6 по приоритету: `GL_ARB_direct_state_access`, `GL_ARB_texture_storage`, `GL_ARB_shader_storage_buffer_object`, `GL_ARB_compute_shader`, `GL_ARB_tessellation_shader`, `GL_ARB_indirect_parameters`.

## 4. Vulkan API (полная поддержка)
### 4.1 Базовый ABI (1.0)
- [ ] `vulkan/vulkan.h`, `vulkan_core.h`, `vulkan_platform.h`; `VkInstance`, `VkPhysicalDevice`, `VkDevice`, `VkQueue`, `VkCommandBuffer`, `VkFence`, `VkSemaphore`, `VkEvent`.
- [ ] Entry points: `vkCreateInstance/DestroyInstance`, `vkEnumerateInstanceExtensionProperties`, `vkCreateDevice/DestroyDevice`, `vkEnumeratePhysicalDevices`, `vkGetPhysicalDeviceProperties/Features/MemoryProperties/QueueFamilyProperties`, `vkGetDeviceQueue`, `vkGetDeviceProcAddr`.
- [ ] Валидация параметров, `VK_ERROR_*` коды, структуры `sType/pNext`, allocation callbacks.
### 4.2 Память и ресурсы
- [ ] `VkDeviceMemory`, memory types/heaps, `vkAllocateMemory/FreeMemory/MapMemory/UnmapMemory/FlushMappedMemoryRanges/InvalidateMappedMemoryRanges`, `vkBindBufferMemory/ImageMemory`.
- [ ] Буферы: `vkCreateBuffer/DestroyBuffer/GetBufferMemoryRequirements`, usage flags, `vkCmdCopyBuffer`, `vkCmdFillBuffer`, `vkCmdUpdateBuffer`.
- [ ] Изображения: `vkCreateImage/DestroyImage`, `vkCreateImageView`, `VkImageAspectFlags`, formats (RGBA/BGRA/RGB565/float/depth/compressed), `vkCmdCopyImage`, `vkCmdCopyBufferToImage/ImageToBuffer`, `vkCmdBlitImage`.
- [ ] Samplers: `vkCreateSampler/DestroySampler`, filter/wrap/anisotropy/mip LOD.
### 4.3 Командный буфер и синхронизация
- [ ] `VkCommandPool`/`VkCommandBuffer`: allocate/free/reset/begin/end, primary/secondary, `vkCmdPipelineBarrier`, `vkCmdBeginRenderPass/EndRenderPass`.
- [ ] Очереди: `vkQueueSubmit2`/`vkQueueSubmit`, `vkQueueWaitIdle`, `vkDeviceWaitIdle`, waits/signals, timeline semaphores (`VK_KHR_synchronization2`).
- [ ] Fences/semaphores/events/queries; memory barriers, cache/flush/invalidate, queue family ownership transfer.
### 4.4 Шейдеры и пайплайны
- [ ] SPIR-V загрузчик/валидатор (1.0–1.6), reflection, specialization constants.
- [ ] `VkShaderModule`: `vkCreateShaderModule/DestroyShaderModule`.
- [ ] Descriptor set layouts/pools/sets: `vkCreateDescriptorSetLayout`, `vkAllocateDescriptorSets`, `vkUpdateDescriptorSets`, `vkCmdBindDescriptorSets`, sampled/storage image/buffer, uniform buffer, push constants.
- [ ] Graphics pipeline: vertex input, input assembly, viewport/scissor, rasterization, multisampling, depth/stencil, color blend, dynamic state, `VkPipelineLayout`, `VkRenderPass`/`VkFramebuffer`.
- [ ] Compute pipeline: `vkCreateComputePipelines`, `vkCmdDispatch`, `vkCmdDispatchIndirect`, work groups, shared memory, barriers.
### 4.5 Рендеринг и WSI
- [ ] `vkCmdDraw`, `vkCmdDrawIndexed`, instanced/indirect draw, vertex/index buffers, `vkCmdSetViewport/Scissor`, clear/copy/blit.
- [ ] Render pass: attachments/load/store/fences, subpasses, MSAA resolve, dynamic rendering (`VK_KHR_dynamic_rendering`).
- [ ] Оконная система: `VK_KHR_surface` + `VK_KHR_meteorit_surface` (или swapchain-мост Meteorit), `VK_KHR_swapchain`, acquire/present, damage, resize, vblank/fence.
- [ ] `VK_KHR_win32_surface`/`VK_KHR_xcb_surface` не нужны; нативный Meteorit-мост обязателен.
### 4.6 Расширения и версии
- [ ] Vulkan 1.1: timeline semaphores, `synchronization2`, `VK_KHR_maintenance1..4`, `VK_EXT_descriptor_indexing` (если требуется).
- [ ] Vulkan 1.2: `VK_KHR_buffer_device_address`, `VK_KHR_shader_atomic_int64`, `VK_EXT_descriptor_indexing`, `VK_KHR_imageless_framebuffer`, `VK_KHR_timeline_semaphore`.
- [ ] Vulkan 1.3/1.4: `VK_KHR_dynamic_rendering`, `VK_EXT_extended_dynamic_state`, `VK_KHR_synchronization2`, `VK_KHR_pipeline_library`, `VK_EXT_descriptor_buffer`, `VK_KHR_calibrated_timestamps` (по необходимости).
- [ ] Валидационные слои (собственный debug layer), `VK_EXT_debug_utils`, маркеры/метки, trampoline/loader, `vkEnumerateInstanceVersion`.
### 4.7 Программный backend
- [ ] CPU backend (эталон): буферы/изображения/пайплайны/дескрипторы/очереди/синхронизация; SPIR-V интерпретатор compute и graphics (vertex/fragment; geometry/tessellation — этап 2).
- [ ] Оптимизации: SSE2/AVX2 SIMD, пул рабочих потоков (после SMP), кэш шейдеров, атомарные операции, memory model/barriers (упрощённо, но корректно).
- [ ] GPU backend: virtio-gpu/Virgl или драйвер через `gpu_driver_ops_t` (2D/3D), синхронизация через DRM fences.
### 4.8 Тесты и приёмка
- [ ] Host-тесты: instance/device, memory/buffer/image, pipeline create/destroy, submit/fence, SPIR-V compute fill/copy/image, graphics triangle/cube, FBO/offscreen, WSI swapchain.
- [ ] QEMU/VirtualBox: Vulkan triangle/cube, compute fill, resize, закрытие окна; снимки экрана и сравнение пикселей.
- [ ] Vulkan CTS-подмножество (core 1.0, затем 1.1–1.4) и отчёт о покрытии; fuzz-тесты валидации.
- [ ] Benchmark: fps, submit latency, memory throughput; сравнение с OpenGL/программным путём.

## 5. Архитектура и интеграция
- [ ] Общий `libmeteorit_gpu`: `mgpu_device`, queues, command buffers, resources, pipelines, fences, memory heaps; DGL/MGL и Vulkan/OpenGL backend'ы поверх него.
- [ ] `DeltaMemObject`/DRM BO как единая память GPU; dmabuf/export/import; кэш-домены; residency/eviction, квоты.
- [ ] Шина событий/ошибок, `ORG_DELTAOS_GPU`, профилировщик, дампы command buffer.
- [ ] Документация API и примеров; миграция `windows_gl_cube` и новых тестов на Vulkan/OpenGL 4.6.
