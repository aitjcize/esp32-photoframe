idf_component_register(
    SRCS "src/epaper.c" "src/epaper_panel.c" "src/epaper_row.c"
    INCLUDE_DIRS "include"
    REQUIRES driver
)
