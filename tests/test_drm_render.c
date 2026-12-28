#include <stdio.h>
#include <stdint.h>
#include <stddef.h>

#include "kernel/syscall.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

int main(void)
{
    CHECK(DRM_CAP_RENDER_NODE == 512u, "render-node capability bit");
    CHECK(DRM_FB_RENDER == 32u, "render BO flag");
    CHECK(drm_render_flags_valid(0u), "empty flags allowed");
    CHECK(drm_render_flags_valid(DRM_FB_OFFSCREEN), "offscreen allowed");
    CHECK(drm_render_flags_valid(DRM_FB_OFFSCREEN | DRM_FB_RENDER),
          "render offscreen allowed");
    CHECK(!drm_render_flags_valid(DRM_FB_SCANOUT), "scanout rejected");
    CHECK(!drm_render_flags_valid(DRM_FB_CURSOR), "cursor rejected");
    CHECK(!drm_render_flags_valid(DRM_FB_OVERLAY), "overlay rejected");
    CHECK(!drm_render_flags_valid(DRM_FB_OFFSCREEN | DRM_FB_ACTIVE),
          "active scanout rejected");
    CHECK(SYS_DRM_RENDER_OPEN == 256u && SYS_DRM_RENDER_CLOSE == 257u &&
          SYS_DRM_RENDER_INFO == 258u &&
          SYS_DRM_RENDER_FB_CREATE == 259u &&
          SYS_DRM_RENDER_FB_DESTROY == 260u &&
          SYS_DRM_RENDER_FB_INFO == 261u &&
          SYS_DRM_RENDER_FB_MAP == 262u &&
          SYS_DRM_RENDER_FB_UNMAP == 263u,
          "render-node syscall numbers");
    CHECK(DRM_RENDER_ABI_VERSION == 1u &&
          DRM_RENDER_CAP_OFFSCREEN_BO == 1u &&
          DRM_RENDER_CAP_MAP == 2u,
          "render-node ABI and caps");
    CHECK(sizeof(struct sys_drm_render_info) == 68u &&
          offsetof(struct sys_drm_render_info, driver) == 36u &&
          offsetof(struct sys_drm_render_info, name) == 52u,
          "render info struct layout");
    puts("DRM RENDER TEST: PASS");
    return 0;
}
