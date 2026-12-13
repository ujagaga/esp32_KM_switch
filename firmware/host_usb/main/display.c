// ST7789 172x320 on the ESP32-S3-LCD-1.47 board, drawn with LVGL.
#include <stdio.h>
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_chip_info.h"
#include "esp_lvgl_port.h"
#include "display.h"

#define LCD_HOST    SPI2_HOST
#define PIN_SCLK    40
#define PIN_MOSI    45
#define PIN_CS      42
#define PIN_DC      41
#define PIN_RST     39
#define PIN_BL      48
#define BL_DUTY_PCT 50      // backlight brightness; kept at 50% or less so the board does not overheat
#define LCD_W       172
#define LCD_H       320
#define LCD_X_GAP   34      // 172-column panel sits in the middle of the ST7789's 240 columns

// Target list: one row per online target, the selected one framed. Rows that don't fit are not shown.
#define LIST_ROWS   4
#define LIST_Y      158
#define LIST_PITCH  32

static lv_obj_t *lbl_index, *lbl_name, *lbl_status, *rows[LIST_ROWS];

static const char *chip_name(uint8_t chip)
{
    return chip == CHIP_ESP32S2 ? "S2" : chip == CHIP_ESP32S3 ? "S3" : chip == CHIP_ESP32C3 ? "C3" : chip == DISPLAY_CHIP_BLE ? "BLE" : "??";
}

void display_init(void)
{
    // Backlight PWM (active high).
    const ledc_timer_config_t bl_timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&bl_timer));
    const ledc_channel_config_t bl = {
        .gpio_num = PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = (1 << 10) * BL_DUTY_PCT / 100,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&bl));

    const spi_bus_config_t bus = {
        .sclk_io_num = PIN_SCLK,
        .mosi_io_num = PIN_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_W * 40 * 2,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io;
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .dc_gpio_num = PIN_DC,
        .cs_gpio_num = PIN_CS,
        .pclk_hz = 40 * 1000 * 1000,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &io));

    esp_lcd_panel_handle_t panel;
    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(panel, LCD_X_GAP, 0));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel, true));

    const lvgl_port_cfg_t lvgl_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    ESP_ERROR_CHECK(lvgl_port_init(&lvgl_cfg));
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = io,
        .panel_handle = panel,
        .buffer_size = LCD_W * 40,
        .double_buffer = true,
        .hres = LCD_W,
        .vres = LCD_H,
        .color_format = LV_COLOR_FORMAT_RGB565,
        .flags = { .buff_dma = true, .swap_bytes = true },
    };
    lvgl_port_add_disp(&disp_cfg);

    lvgl_port_lock(0);
    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
    lv_obj_set_style_text_color(scr, lv_color_white(), 0);

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "KM Switch");
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 6);

    lbl_index = lv_label_create(scr);
    lv_obj_set_style_text_font(lbl_index, &lv_font_montserrat_48, 0);
    lv_obj_align(lbl_index, LV_ALIGN_TOP_MID, 0, 34);

    lbl_name = lv_label_create(scr);
    lv_obj_set_style_text_font(lbl_name, &lv_font_montserrat_20, 0);
    lv_obj_align(lbl_name, LV_ALIGN_TOP_MID, 0, 96);

    lbl_status = lv_label_create(scr);
    lv_obj_set_style_text_font(lbl_status, &lv_font_montserrat_20, 0);
    lv_obj_align(lbl_status, LV_ALIGN_TOP_MID, 0, 124);

    for (int i = 0; i < LIST_ROWS; i++) {
        rows[i] = lv_label_create(scr);
        lv_obj_set_width(rows[i], LCD_W - 12);
        lv_obj_set_pos(rows[i], 6, LIST_Y + i * LIST_PITCH);
        lv_label_set_long_mode(rows[i], LV_LABEL_LONG_MODE_CLIP);   // truncate long names
        lv_obj_set_style_text_font(rows[i], &lv_font_montserrat_16, 0);
        lv_obj_set_style_pad_all(rows[i], 4, 0);
        lv_obj_set_style_radius(rows[i], 4, 0);
        // Border always 1 px, only visible on the selected row, so rows don't shift.
        lv_obj_set_style_border_width(rows[i], 1, 0);
        lv_obj_set_style_border_color(rows[i], lv_palette_main(LV_PALETTE_GREY), 0);
        lv_obj_set_style_border_opa(rows[i], LV_OPA_TRANSP, 0);
        lv_obj_add_flag(rows[i], LV_OBJ_FLAG_HIDDEN);
    }

    lv_obj_t *hint = lv_label_create(scr);
    lv_label_set_text(hint, "ScrollLock to switch");
    lv_obj_set_style_text_color(hint, lv_palette_main(LV_PALETTE_GREY), 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -6);
    lvgl_port_unlock();

    display_show(NULL, 0, -1);
}

void display_show(const display_client_t *clients, int count, int selected)
{
    lvgl_port_lock(0);
    // Online targets only; "no device" when none is online.
    int row = 0;
    for (int i = 0; i < count && row < LIST_ROWS; i++) {
        if (!clients[i].online) {
            continue;
        }
        const uint8_t *m = clients[i].mac;
        lv_label_set_text_fmt(rows[row], "%s %02x%02x%02x", chip_name(clients[i].chip), m[3], m[4], m[5]);
        lv_obj_set_style_border_opa(rows[row], i == selected ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(rows[row], LV_OBJ_FLAG_HIDDEN);
        row++;
    }
    if (row == 0) {
        lv_label_set_text(rows[0], "no device");
        lv_obj_set_style_border_opa(rows[0], LV_OPA_TRANSP, 0);
        lv_obj_remove_flag(rows[0], LV_OBJ_FLAG_HIDDEN);
        row = 1;
    }
    for (; row < LIST_ROWS; row++) {
        lv_obj_add_flag(rows[row], LV_OBJ_FLAG_HIDDEN);
    }

    if (selected < 0) {
        lv_label_set_text(lbl_index, "-");
        lv_label_set_text(lbl_name, "no client");
        lv_label_set_text(lbl_status, "waiting");
        lv_obj_set_style_text_color(lbl_status, lv_palette_main(LV_PALETTE_GREY), 0);
    } else {
        const display_client_t *c = &clients[selected];
        lv_label_set_text_fmt(lbl_index, "%d", selected + 1);
        lv_label_set_text_fmt(lbl_name, "%s %02x%02x%02x", chip_name(c->chip), c->mac[3], c->mac[4], c->mac[5]);
        lv_label_set_text(lbl_status, c->online ? "online" : "offline");
        lv_obj_set_style_text_color(lbl_status, lv_palette_main(c->online ? LV_PALETTE_GREEN : LV_PALETTE_RED), 0);
    }
    lvgl_port_unlock();
}
