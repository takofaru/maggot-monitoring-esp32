#include "lcd_i2c.h"

#include <string.h>
#include "driver/i2c_master.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_rom_sys.h"

#define LCD_BACKLIGHT   0x08
#define LCD_ENABLE      0x04
#define LCD_RS          0x01

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;

static void pcf_write(uint8_t data)
{
    if (!s_dev) {
        return;
    }
    uint8_t val = data | LCD_BACKLIGHT;
    i2c_master_transmit(s_dev, &val, 1, 50);
}

static void pulse_enable(uint8_t data)
{
    pcf_write(data | LCD_ENABLE);
    esp_rom_delay_us(1);
    pcf_write(data & ~LCD_ENABLE);
    esp_rom_delay_us(50);
}

static void write_nibble(uint8_t nibble, uint8_t mode)
{
    uint8_t val = (nibble & 0xF0) | mode;
    pcf_write(val);
    pulse_enable(val);
}

static void send_byte(uint8_t val, uint8_t mode)
{
    write_nibble(val & 0xF0, mode);
    write_nibble((val << 4) & 0xF0, mode);
}

static void send_cmd(uint8_t cmd)
{
    send_byte(cmd, 0);
}

static void send_char(char ch)
{
    send_byte((uint8_t)ch, LCD_RS);
}

esp_err_t lcd_i2c_init(gpio_num_t sda, gpio_num_t scl, uint8_t addr)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = scl,
        .sda_io_num = sda,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err != ESP_OK) {
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    err = i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        return err;
    }

    esp_rom_delay_us(50000);
    write_nibble(0x30, 0);
    esp_rom_delay_us(5000);
    write_nibble(0x30, 0);
    esp_rom_delay_us(200);
    write_nibble(0x30, 0);
    esp_rom_delay_us(200);
    write_nibble(0x20, 0); // 4-bit mode
    esp_rom_delay_us(200);

    send_cmd(0x28); // 2 lines, 5x8 font
    send_cmd(0x0C); // Display ON, cursor OFF
    send_cmd(0x06); // Entry mode: increment
    lcd_i2c_clear();
    return ESP_OK;
}

void lcd_i2c_clear(void)
{
    send_cmd(0x01);
    esp_rom_delay_us(2500);
}

void lcd_i2c_center(int row, const char *text)
{
    if (!s_dev || row < 0 || row > 1) {
        return;
    }
    char line[17];
    memset(line, ' ', 16);
    line[16] = '\0';

    if (text) {
        size_t len = strlen(text);
        if (len > 16) {
            len = 16;
        }
        size_t pos = (16 - len) / 2;
        memcpy(line + pos, text, len);
    }

    send_cmd((uint8_t)(0x80 | (row == 0 ? 0x00 : 0x40)));
    for (int i = 0; i < 16; i++) {
        send_char(line[i]);
    }
}
