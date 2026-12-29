#ifndef LAB_EVB_PANEL_H
#define LAB_EVB_PANEL_H
#include "board_pins.h"
#include "im_error.h"
#include "lcd_tft050_v30a05t.h"

static inline const lcd_panel_t *evb_bind_panel(void)
{
    const lcd_tft050_v30a05t_pin_config_t pins = {
        .rst = BOARD_LCD_RST, .pwr = BOARD_LCD_PWREN
    };
    error_code_t rc = lcd_tft050_v30a05t_set_pins(&pins);
    return (rc == IM_OK || rc == IM_ERR_ALREADY_EXISTS) ?
        lcd_tft050_v30a05t_get_panel() : NULL;
}
#endif
