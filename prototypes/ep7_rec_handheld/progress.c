/* SPDX-License-Identifier: Apache-2.0
 * E-P7 GUI layer drawing and transparent clear adapted from Caduceus high_res
 * (Copyright 2026 cakelesscoder), see NOTICE.
 */
#include <stdint.h>

typedef struct {
    unsigned x, y, width, height;
} Rect;

enum { LEFT = 186, TOP = 228, WIDTH = 324, HEIGHT = 24, PANEL_CENTER = 348 };
static volatile const uint32_t *const surfaces = (const uint32_t *)0x6246aab8u;
static unsigned orientation;
volatile unsigned ep7hr_progress_active;

unsigned ep7hr_screen_orientation(void);
void ep7hr_screen_begin(void);
void ep7hr_screen_end(void);
void ep7hr_screen_present(void);
void ep7hr_screen_rect(uint32_t surface, const Rect *rect, unsigned color);
void ep7hr_screen_clear(uint32_t surface, const Rect *rect);

static Rect rotate(Rect rect)
{
    if (orientation == 8)
        return (Rect){PANEL_CENTER + 240 - rect.y - rect.height,
                      rect.x - 108, rect.height, rect.width};
    if (orientation == 6)
        return (Rect){rect.y + 108, PANEL_CENTER + 240 - rect.x - rect.width,
                      rect.height, rect.width};
    return rect;
}

static void rect(unsigned x, unsigned y, unsigned width, unsigned height, unsigned color)
{
    Rect area = rotate((Rect){x, y, width, height});
    for (unsigned i = 0; i < 2; i++) {
        uint32_t surface = surfaces[i];
        if (surface)
            ep7hr_screen_rect(surface, &area, color);
    }
}

void ep7hr_progress(unsigned filled)
{
    if (!surfaces[0] && !surfaces[1])
        return;
    if (!ep7hr_progress_active)
        orientation = ep7hr_screen_orientation();
    ep7hr_screen_begin();
    rect(LEFT, TOP, WIDTH, 2, 2);
    rect(LEFT, TOP + HEIGHT - 2, WIDTH, 2, 2);
    rect(LEFT, TOP + 2, 2, HEIGHT - 4, 2);
    rect(LEFT + WIDTH - 2, TOP + 2, 2, HEIGHT - 4, 2);
    rect(LEFT + 2, TOP + 2, filled, HEIGHT - 4, 2);
    if (filled < WIDTH - 4)
        rect(LEFT + 2 + filled, TOP + 2, WIDTH - 4 - filled, HEIGHT - 4, 6);
    ep7hr_screen_end();
    ep7hr_progress_active = 1;
    ep7hr_screen_present();
}

void ep7hr_progress_clear(void)
{
    if (!ep7hr_progress_active)
        return;
    ep7hr_progress_active = 0;
    Rect area = rotate((Rect){LEFT, TOP, WIDTH, HEIGHT});
    ep7hr_screen_begin();
    while (area.height) {
        Rect part = area;
        if (part.height > 56)
            part.height = 56;
        for (unsigned i = 0; i < 2; i++) {
            uint32_t surface = surfaces[i];
            if (surface)
                ep7hr_screen_clear(surface, &part);
        }
        area.y += part.height;
        area.height -= part.height;
    }
    ep7hr_screen_end();
    ep7hr_screen_present();
}
