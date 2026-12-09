// ST7789 172x320 on the ESP32-S3-LCD-1.47 board, drawn with LVGL.
#include <stdio.h>
#include "driver/gpio.h"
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
#define LCD_W       172
#define LCD_H       320
#define LCD_X_GAP   34      // 172-column panel sits in the middle of the ST7789's 240 columns

#define MAX_LIST    9

static lv_obj_t *lbl_index, *lbl_name, *lbl_status, *lbl_list;

static const char *chip_name(uint8_t chip)
{
    return chip == CHIP_ESP32S2 ? "S2" : chip == CHIP_ESP32S3 ? "S3" : chip == DISPLAY_CHIP_BLE ? "BLE" : "??";
}

void display_init(void)
{
    gpio_config_t bl = { .pin_bit_mask = 1ULL << PIN_BL, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&bl));
    gpio_set_level(PIN_BL, 1);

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

    lbl_list = lv_label_create(scr);
    lv_obj_align(lbl_list, LV_ALIGN_TOP_LEFT, 8, 166);
    lvgl_port_unlock();

    display_show(NULL, 0, -1);
}

void display_show(const display_client_t *clients, int count, int selected)
{
    char list[MAX_LIST * 24] = "";
    size_t pos = 0;

    for (int i = 0; i < count && i < MAX_LIST; i++) {
        const uint8_t *m = clients[i].mac;
        if (clients[i].chip == DISPLAY_CHIP_BLE) {
            pos += snprintf(list + pos, sizeof(list) - pos, "%s%d BLE %s\n",
                            i == selected ? ">" : "  ", i + 1, clients[i].online ? "on" : "off");
            continue;
        }
        pos += snprintf(list + pos, sizeof(list) - pos, "%s%d %s %02x%02x%02x %s\n",
                        i == selected ? ">" : "  ", i + 1, chip_name(clients[i].chip),
                        m[3], m[4], m[5], clients[i].online ? "on" : "off");
    }

    lvgl_port_lock(0);
    if (selected < 0) {
        lv_label_set_text(lbl_index, "-");
        lv_label_set_text(lbl_name, "no client");
        lv_label_set_text(lbl_status, "waiting");
        lv_obj_set_style_text_color(lbl_status, lv_palette_main(LV_PALETTE_GREY), 0);
    } else {
        const display_client_t *c = &clients[selected];
        lv_label_set_text_fmt(lbl_index, "%d", selected + 1);
        if (c->chip == DISPLAY_CHIP_BLE) {
            lv_label_set_text(lbl_name, "BLE");
        } else {
            lv_label_set_text_fmt(lbl_name, "%s %02x%02x%02x", chip_name(c->chip), c->mac[3], c->mac[4], c->mac[5]);
        }
        lv_label_set_text(lbl_status, c->online ? "online" : "offline");
        lv_obj_set_style_text_color(lbl_status, lv_palette_main(c->online ? LV_PALETTE_GREEN : LV_PALETTE_RED), 0);
    }
    lv_label_set_text(lbl_list, list);
    lvgl_port_unlock();
}
