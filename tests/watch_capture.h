// Test image only. Capture the actual RGB565 frame passed to the TFT.
static uint16_t *pixels;
void captureFrame(lv_disp_drv_t *drv, const lv_area_t *area, lv_color_t *c)
{
    size_t width = area->x2 - area->x1 + 1;
    for (int y = area->y1; y <= area->y2; ++y) {
        memcpy(pixels + y*240 + area->x1, c, width*2);
        c += width;
    }
    lv_disp_flush_ready(drv);
}
void testCommand(const char *line)
{
    int page;
    if (sscanf(line, "page %d", &page) == 1 && page >= 0 && page <= 6) {
        wakeDisplay();
        if (editor) closeClock();
        if (detailPanel) closeDetails(nullptr);
        if (page == 5) showClockEditor(nullptr);
        else if (page == 6) showDetails(nullptr);
        else lv_obj_set_tile_id(tileview, page, 0, LV_ANIM_OFF);
    } else if (!strcmp(line, "frame") && displayOn) {
        auto *d = lv_disp_get_default();
        pixels = (uint16_t *)ps_malloc(240*240*2);
        if (!pixels) return;
        auto previous = d->driver->flush_cb;
        d->driver->flush_cb = captureFrame;
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(d);
        d->driver->flush_cb = previous;
        Serial.println("RGB565");
        Serial.write((const uint8_t *)pixels, 240*240*2);
        free(pixels);
        pixels = nullptr;
    } else if (!strcmp(line,"role test")) {
        if (lv_obj_has_state(roleSwitch, LV_STATE_CHECKED))
            lv_obj_clear_state(roleSwitch, LV_STATE_CHECKED);
        else lv_obj_add_state(roleSwitch, LV_STATE_CHECKED);
        lv_event_send(roleSwitch, LV_EVENT_VALUE_CHANGED, nullptr);
    }
}
