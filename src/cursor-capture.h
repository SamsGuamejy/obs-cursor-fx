#pragma once

#include <stdint.h>

/*
 * Cursor capture helper for the cursor-fx plugin.
 *
 * Ported from plugins/win-capture/cursor-capture.{c,h}: it captures the system
 * cursor (screen position, hotspot, bitmap as a GPU texture, visibility and the
 * monochrome flag). The original cursor_draw() is intentionally NOT ported here
 * because cursor-fx renders the cursor itself with its own transforms (scale,
 * rotation, drop shadow).
 *
 * Requires <windows.h> and <obs.h> to be included before this header.
 */

struct cached_cursor {
	gs_texture_t *texture;
	uint32_t cx;
	uint32_t cy;
};

struct cursor_data {
	gs_texture_t *texture;
	HCURSOR current_cursor;
	POINT cursor_pos;
	long x_hotspot;
	long y_hotspot;
	bool visible;
	bool monochrome;

	uint32_t last_cx;
	uint32_t last_cy;

	DARRAY(struct cached_cursor) cached_textures;
};

/* Must be called from within a graphics context (it creates/updates textures). */
extern void cursor_capture(struct cursor_data *data);

/* Frees cached textures. Must be called from within a graphics context. */
extern void cursor_data_free(struct cursor_data *data);
