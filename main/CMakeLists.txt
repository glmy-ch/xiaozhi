idf_component_register(
    SRCS "main.c"
         "button/xiaozhi_button.c"
         "internet/xiaozhi_wifi.c"
         "display/xiaozhi_lcd_tjpgd.c"
         "display/xiaozhi_display.c"
    INCLUDE_DIRS "."
                 "button"
                 "internet"
                 "display"
)
