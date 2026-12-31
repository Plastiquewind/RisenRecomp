/* The screen shape the graphics menu is given (game.c port_game_loaded64); apart from it for tests/test_menu_shape.py. */
#ifndef MENU_SHAPE_H
#define MENU_SHAPE_H

/* The menu's own table: 16:10, 16:9, 5:4, 4:3. It keeps a size whose shape is less than 0.01 from one of them. */
static const float menu_shapes[4] = { 1.6f, 16.0f / 9.0f, 1.25f, 4.0f / 3.0f };
#define MENU_SHAPE_5_4 2

/* The value to put in place of 5:4 for a width x height screen, or 0 to leave the table alone: the screen has one of
 * the four shapes, or no size is known. The host rounds the width of a size in the screen's shape up to a multiple of
 * 8 (d3d9_modes.inc), which makes it up to 0.0111 wider at 720 lines, so the value is 0.005 above the exact shape. */
static inline float menu_shape(int width, int height) {
    if (width <= 0 || height <= 0 || width < height) return 0.0f;
    float shape = (float)width / (float)height;
    for (int i = 0; i < 4; i++) {
        float d = shape - menu_shapes[i];
        if (d > -0.005f && d < 0.005f) return 0.0f;
    }
    return shape + 0.005f;
}
#endif
