/*
 * cursor-fx — cursor effects filter for tutorials.
 *
 * A video filter (apply it to a "Display Capture" source) that draws an
 * enhanced mouse cursor on top of the captured image:
 *   - the real system cursor, magnified and with a soft drop shadow;
 *   - a quick "shrink" pulse on click (and a stronger one on double-click);
 *   - smoothed (eased) cursor movement;
 *   - a tilt towards the movement direction.
 *
 * The native cursor of the capture source should be disabled ("Capture Cursor")
 * to avoid drawing two cursors.
 *
 * Coordinate mapping: the system cursor position (GetCursorInfo) is in virtual
 * desktop screen coordinates. We resolve the captured monitor rectangle (the
 * one under the cursor in Auto mode, or an explicit index) and map the cursor
 * into the filter's [0..1] space, then into pixels using the parent base size.
 *
 * Windows only.
 */

#include <windows.h>
#include <math.h>

#include <obs-module.h>
#include <graphics/vec2.h>
#include <graphics/vec4.h>
#include <util/platform.h>
#include <util/dstr.h>

#include "cursor-capture.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("cursor-fx", "en-US")

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Cursor effects for tutorials (magnify, drop shadow, click pulse, smoothing, tilt)";
}

#define DEG2RAD 0.01745329252f

/* settings keys */
#define S_ENLARGE "enlarge"
#define S_SCALE "scale"
#define S_SHADOW "shadow"
#define S_SHADOW_OPACITY "shadow_opacity"
#define S_SHADOW_OFFSET_X "shadow_offset_x"
#define S_SHADOW_OFFSET_Y "shadow_offset_y"
#define S_SHADOW_SOFTNESS "shadow_softness"
#define S_SMOOTH "smooth"
#define S_SMOOTH_SPEED "smooth_speed"
#define S_CLICK "click"
#define S_CLICK_DIP "click_dip"
#define S_CLICK_DURATION "click_duration"
#define S_DCLICK_EXTRA "dclick_extra"
#define S_ROTATE "rotate"
#define S_ROTATE_MAX "rotate_max"
#define S_ROTATE_GAIN "rotate_gain"
#define S_ZOOM_FACTOR "zoom_factor"
#define S_ZOOM_SPEED "zoom_speed"
#define S_MONITOR "monitor"

struct cursor_fx {
	obs_source_t *context;

	obs_hotkey_id hide_hotkey;
	bool hidden; /* toggled by the hide hotkey */

	obs_hotkey_id zoom_hotkey;
	bool zoom_active; /* toggled by the zoom hotkey */

	struct cursor_data cursor;

	gs_effect_t *shadow_effect;
	gs_eparam_t *p_image;
	gs_eparam_t *p_texel;
	gs_eparam_t *p_opacity;
	gs_eparam_t *p_color;
	gs_eparam_t *p_zoom_center;
	gs_eparam_t *p_zoom_amount;

	/* timing */
	uint64_t last_ns;

	/* rendered (smoothed) position, in parent base pixel space */
	bool have_pos;
	float pos_x, pos_y;
	float prev_x, prev_y;
	float angle_deg; /* current tilt */

	/* digital zoom-follow state */
	float zoom_level;       /* animated current zoom (1 = off) */
	float zoom_cx, zoom_cy; /* clamped normalized zoom center */
	float draw_x, draw_y;   /* cursor draw position (zoom-transformed) */

	/* click pulse state */
	bool btn_down;
	uint64_t last_click_ns;
	float click_anim;     /* 1 right after a click, decays to 0 */
	float click_strength; /* dip amount of the active pulse */

	/* settings */
	bool enlarge;
	float scale;
	bool shadow;
	float shadow_opacity;
	float shadow_offset_x, shadow_offset_y;
	float shadow_softness;
	bool smooth;
	float smooth_speed;
	bool click_enabled;
	float click_dip;
	float click_duration;
	float dclick_extra;
	bool rotate_enabled;
	float rotate_max;
	float rotate_gain;
	float zoom_factor;
	float zoom_speed;
	int monitor_sel; /* -1 = auto (monitor under cursor) */
};

static const char *cursor_fx_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("CursorFX");
}

static void cursor_fx_update(void *data, obs_data_t *settings)
{
	struct cursor_fx *f = data;

	f->enlarge = obs_data_get_bool(settings, S_ENLARGE);
	f->scale = (float)obs_data_get_double(settings, S_SCALE);

	f->shadow = obs_data_get_bool(settings, S_SHADOW);
	f->shadow_opacity = (float)obs_data_get_double(settings, S_SHADOW_OPACITY);
	f->shadow_offset_x = (float)obs_data_get_double(settings, S_SHADOW_OFFSET_X);
	f->shadow_offset_y = (float)obs_data_get_double(settings, S_SHADOW_OFFSET_Y);
	f->shadow_softness = (float)obs_data_get_double(settings, S_SHADOW_SOFTNESS);

	f->smooth = obs_data_get_bool(settings, S_SMOOTH);
	f->smooth_speed = (float)obs_data_get_double(settings, S_SMOOTH_SPEED);

	f->click_enabled = obs_data_get_bool(settings, S_CLICK);
	f->click_dip = (float)obs_data_get_double(settings, S_CLICK_DIP);
	f->click_duration = (float)obs_data_get_double(settings, S_CLICK_DURATION);
	f->dclick_extra = (float)obs_data_get_double(settings, S_DCLICK_EXTRA);

	f->rotate_enabled = obs_data_get_bool(settings, S_ROTATE);
	f->rotate_max = (float)obs_data_get_double(settings, S_ROTATE_MAX);
	f->rotate_gain = (float)obs_data_get_double(settings, S_ROTATE_GAIN);

	f->zoom_factor = (float)obs_data_get_double(settings, S_ZOOM_FACTOR);
	f->zoom_speed = (float)obs_data_get_double(settings, S_ZOOM_SPEED);

	f->monitor_sel = (int)obs_data_get_int(settings, S_MONITOR);
}

static void toggle_hide_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	struct cursor_fx *f = data;
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (pressed)
		f->hidden = !f->hidden;
}

static void toggle_zoom_hotkey(void *data, obs_hotkey_id id, obs_hotkey_t *hotkey, bool pressed)
{
	struct cursor_fx *f = data;
	UNUSED_PARAMETER(id);
	UNUSED_PARAMETER(hotkey);
	if (pressed)
		f->zoom_active = !f->zoom_active;
}

static void *cursor_fx_create(obs_data_t *settings, obs_source_t *context)
{
	struct cursor_fx *f = bzalloc(sizeof(*f));
	char *effect_path = obs_module_file("cursor-fx.effect");

	f->context = context;
	f->hide_hotkey = OBS_INVALID_HOTKEY_ID;
	f->zoom_hotkey = OBS_INVALID_HOTKEY_ID;
	f->zoom_level = 1.0f;

	obs_enter_graphics();
	f->shadow_effect = gs_effect_create_from_file(effect_path, NULL);
	obs_leave_graphics();

	bfree(effect_path);

	if (!f->shadow_effect) {
		blog(LOG_ERROR, "[cursor-fx] failed to load cursor-fx.effect");
		bfree(f);
		return NULL;
	}

	f->p_image = gs_effect_get_param_by_name(f->shadow_effect, "image");
	f->p_texel = gs_effect_get_param_by_name(f->shadow_effect, "texel");
	f->p_opacity = gs_effect_get_param_by_name(f->shadow_effect, "opacity");
	f->p_color = gs_effect_get_param_by_name(f->shadow_effect, "shadow_color");
	f->p_zoom_center = gs_effect_get_param_by_name(f->shadow_effect, "zoom_center");
	f->p_zoom_amount = gs_effect_get_param_by_name(f->shadow_effect, "zoom_amount");

	f->hide_hotkey = obs_hotkey_register_source(context, "CursorFX.ToggleHide",
						    obs_module_text("Hotkey.ToggleHide"), toggle_hide_hotkey, f);
	f->zoom_hotkey = obs_hotkey_register_source(context, "CursorFX.ToggleZoom",
						    obs_module_text("Hotkey.ToggleZoom"), toggle_zoom_hotkey, f);

	cursor_fx_update(f, settings);
	return f;
}

static void cursor_fx_destroy(void *data)
{
	struct cursor_fx *f = data;

	if (f->hide_hotkey != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(f->hide_hotkey);
	if (f->zoom_hotkey != OBS_INVALID_HOTKEY_ID)
		obs_hotkey_unregister(f->zoom_hotkey);

	obs_enter_graphics();
	cursor_data_free(&f->cursor);
	gs_effect_destroy(f->shadow_effect);
	obs_leave_graphics();

	bfree(f);
}

static void cursor_fx_defaults(obs_data_t *settings)
{
	obs_data_set_default_bool(settings, S_ENLARGE, true);
	obs_data_set_default_double(settings, S_SCALE, 2.0);

	obs_data_set_default_bool(settings, S_SHADOW, true);
	obs_data_set_default_double(settings, S_SHADOW_OPACITY, 0.45);
	obs_data_set_default_double(settings, S_SHADOW_OFFSET_X, 4.0);
	obs_data_set_default_double(settings, S_SHADOW_OFFSET_Y, 6.0);
	obs_data_set_default_double(settings, S_SHADOW_SOFTNESS, 2.5);

	obs_data_set_default_bool(settings, S_SMOOTH, true);
	obs_data_set_default_double(settings, S_SMOOTH_SPEED, 16.0);

	obs_data_set_default_bool(settings, S_CLICK, true);
	obs_data_set_default_double(settings, S_CLICK_DIP, 0.4);
	obs_data_set_default_double(settings, S_CLICK_DURATION, 0.18);
	obs_data_set_default_double(settings, S_DCLICK_EXTRA, 0.2);

	obs_data_set_default_bool(settings, S_ROTATE, true);
	obs_data_set_default_double(settings, S_ROTATE_MAX, 16.0);
	obs_data_set_default_double(settings, S_ROTATE_GAIN, 0.6);

	obs_data_set_default_double(settings, S_ZOOM_FACTOR, 2.0);
	obs_data_set_default_double(settings, S_ZOOM_SPEED, 8.0);

	obs_data_set_default_int(settings, S_MONITOR, -1);
}

static bool enlarge_modified(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	obs_property_set_visible(obs_properties_get(props, S_SCALE), obs_data_get_bool(s, S_ENLARGE));
	UNUSED_PARAMETER(p);
	return true;
}

static bool shadow_modified(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	bool v = obs_data_get_bool(s, S_SHADOW);
	obs_property_set_visible(obs_properties_get(props, S_SHADOW_OPACITY), v);
	obs_property_set_visible(obs_properties_get(props, S_SHADOW_OFFSET_X), v);
	obs_property_set_visible(obs_properties_get(props, S_SHADOW_OFFSET_Y), v);
	obs_property_set_visible(obs_properties_get(props, S_SHADOW_SOFTNESS), v);
	UNUSED_PARAMETER(p);
	return true;
}

static bool smooth_modified(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	obs_property_set_visible(obs_properties_get(props, S_SMOOTH_SPEED), obs_data_get_bool(s, S_SMOOTH));
	UNUSED_PARAMETER(p);
	return true;
}

static bool click_modified(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	bool v = obs_data_get_bool(s, S_CLICK);
	obs_property_set_visible(obs_properties_get(props, S_CLICK_DIP), v);
	obs_property_set_visible(obs_properties_get(props, S_CLICK_DURATION), v);
	obs_property_set_visible(obs_properties_get(props, S_DCLICK_EXTRA), v);
	UNUSED_PARAMETER(p);
	return true;
}

static bool rotate_modified(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	bool v = obs_data_get_bool(s, S_ROTATE);
	obs_property_set_visible(obs_properties_get(props, S_ROTATE_MAX), v);
	obs_property_set_visible(obs_properties_get(props, S_ROTATE_GAIN), v);
	UNUSED_PARAMETER(p);
	return true;
}

static obs_properties_t *cursor_fx_properties(void *data)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	p = obs_properties_add_bool(props, S_ENLARGE, obs_module_text("Enlarge"));
	obs_property_set_modified_callback(p, enlarge_modified);
	obs_properties_add_float_slider(props, S_SCALE, obs_module_text("Scale"), 1.0, 4.0, 0.05);

	p = obs_properties_add_bool(props, S_SHADOW, obs_module_text("Shadow"));
	obs_property_set_modified_callback(p, shadow_modified);
	obs_properties_add_float_slider(props, S_SHADOW_OPACITY, obs_module_text("Shadow.Opacity"), 0.0, 1.0, 0.01);
	obs_properties_add_float_slider(props, S_SHADOW_OFFSET_X, obs_module_text("Shadow.OffsetX"), -40.0, 40.0, 1.0);
	obs_properties_add_float_slider(props, S_SHADOW_OFFSET_Y, obs_module_text("Shadow.OffsetY"), -40.0, 40.0, 1.0);
	obs_properties_add_float_slider(props, S_SHADOW_SOFTNESS, obs_module_text("Shadow.Softness"), 0.0, 8.0, 0.1);

	p = obs_properties_add_bool(props, S_SMOOTH, obs_module_text("Smooth"));
	obs_property_set_modified_callback(p, smooth_modified);
	obs_properties_add_float_slider(props, S_SMOOTH_SPEED, obs_module_text("Smooth.Speed"), 1.0, 60.0, 1.0);

	p = obs_properties_add_bool(props, S_CLICK, obs_module_text("Click"));
	obs_property_set_modified_callback(p, click_modified);
	obs_properties_add_float_slider(props, S_CLICK_DIP, obs_module_text("Click.Dip"), 0.0, 0.9, 0.01);
	obs_properties_add_float_slider(props, S_CLICK_DURATION, obs_module_text("Click.Duration"), 0.05, 1.0, 0.01);
	obs_properties_add_float_slider(props, S_DCLICK_EXTRA, obs_module_text("Click.DoubleExtra"), 0.0, 0.5, 0.01);

	p = obs_properties_add_bool(props, S_ROTATE, obs_module_text("Rotate"));
	obs_property_set_modified_callback(p, rotate_modified);
	obs_properties_add_float_slider(props, S_ROTATE_MAX, obs_module_text("Rotate.Max"), 0.0, 60.0, 1.0);
	obs_properties_add_float_slider(props, S_ROTATE_GAIN, obs_module_text("Rotate.Gain"), 0.05, 3.0, 0.05);

	obs_properties_add_text(props, "zoom_info", obs_module_text("Zoom.Info"), OBS_TEXT_INFO);
	obs_properties_add_float_slider(props, S_ZOOM_FACTOR, obs_module_text("Zoom.Factor"), 1.0, 5.0, 0.1);
	obs_properties_add_float_slider(props, S_ZOOM_SPEED, obs_module_text("Zoom.Speed"), 1.0, 30.0, 1.0);

	p = obs_properties_add_list(props, S_MONITOR, obs_module_text("Monitor"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Monitor.Auto"), -1);
	for (int i = 0; i < 8; i++) {
		struct dstr name = {0};
		dstr_printf(&name, "%s %d", obs_module_text("Monitor.Index"), i + 1);
		obs_property_list_add_int(p, name.array, i);
		dstr_free(&name);
	}

	UNUSED_PARAMETER(data);
	return props;
}

/* ------------------------------------------------------------------ */
/* monitor resolution                                                 */

/* resolve a monitor rectangle by its index in EnumDisplayMonitors order */
struct mon_search {
	int want;
	int idx;
	RECT rect;
	bool found;
};

static BOOL CALLBACK enum_mon_idx(HMONITOR handle, HDC hdc, LPRECT rect, LPARAM param)
{
	struct mon_search *s = (struct mon_search *)param;
	UNUSED_PARAMETER(handle);
	UNUSED_PARAMETER(hdc);

	if (s->idx == s->want) {
		s->rect = *rect;
		s->found = true;
		return FALSE;
	}
	s->idx++;
	return TRUE;
}

static bool resolve_by_index(int index, RECT *out)
{
	struct mon_search s = {0};
	s.want = index;
	EnumDisplayMonitors(NULL, NULL, enum_mon_idx, (LPARAM)&s);
	if (s.found) {
		*out = s.rect;
		return true;
	}
	return false;
}

/* resolve a monitor rectangle by its device id (as stored by the DXGI display
 * capture source in its "monitor_id" setting) */
struct mon_devsearch {
	const char *device_id;
	RECT rect;
	bool found;
};

static BOOL CALLBACK enum_mon_devid(HMONITOR handle, HDC hdc, LPRECT rect, LPARAM param)
{
	struct mon_devsearch *s = (struct mon_devsearch *)param;
	UNUSED_PARAMETER(hdc);

	MONITORINFOEXA mi;
	mi.cbSize = sizeof(mi);
	if (GetMonitorInfoA(handle, (LPMONITORINFO)&mi)) {
		DISPLAY_DEVICEA dev;
		dev.cb = sizeof(dev);
		if (EnumDisplayDevicesA(mi.szDevice, 0, &dev, EDD_GET_DEVICE_INTERFACE_NAME)) {
			if (strcmp(s->device_id, dev.DeviceID) == 0) {
				s->rect = *rect;
				s->found = true;
				return FALSE;
			}
		}
	}
	return TRUE;
}

static bool resolve_by_device_id(const char *device_id, RECT *out)
{
	struct mon_devsearch s = {0};
	s.device_id = device_id;
	EnumDisplayMonitors(NULL, NULL, enum_mon_devid, (LPARAM)&s);
	if (s.found) {
		*out = s.rect;
		return true;
	}
	return false;
}

/* Resolve the rectangle of the monitor we should map the cursor into.
 * Priority: manual override -> the monitor actually captured by the parent
 * "Display Capture" source -> the monitor currently under the cursor. The
 * parent lookup is what makes multi-monitor correct: the cursor is only drawn
 * when it is on the captured monitor (handled by the [0,1] range check in the
 * caller). */
static bool get_monitor_rect(struct cursor_fx *f, RECT *out)
{
	/* 1. Manual override */
	if (f->monitor_sel >= 0) {
		if (resolve_by_index(f->monitor_sel, out))
			return true;
	} else {
		/* 2. Auto: read the captured monitor from the parent source */
		obs_source_t *parent = obs_filter_get_parent(f->context);
		const char *pid = parent ? obs_source_get_id(parent) : NULL;
		if (pid && strcmp(pid, "monitor_capture") == 0) {
			obs_data_t *ps = obs_source_get_settings(parent);
			bool ok = false;
			const char *mid = obs_data_get_string(ps, "monitor_id");
			if (mid && *mid && strcmp(mid, "DUMMY") != 0) {
				ok = resolve_by_device_id(mid, out); /* DXGI capture */
			} else {
				ok = resolve_by_index((int)obs_data_get_int(ps, "monitor"), out); /* GDI capture */
			}
			obs_data_release(ps);
			if (ok)
				return true;
		}
	}

	/* 3. Fallback: the monitor currently under the cursor (single-monitor, or
	 * a non-monitor parent such as window/game capture) */
	HMONITOR h = MonitorFromPoint(f->cursor.cursor_pos, MONITOR_DEFAULTTONEAREST);
	if (h) {
		MONITORINFO mi = {0};
		mi.cbSize = sizeof(mi);
		if (GetMonitorInfo(h, &mi)) {
			*out = mi.rcMonitor;
			return true;
		}
	}
	return false;
}

/* ------------------------------------------------------------------ */

static inline float clampf(float v, float lo, float hi)
{
	return v < lo ? lo : (v > hi ? hi : v);
}

static void cursor_fx_advance(struct cursor_fx *f, float dt, float base_w, float base_h, bool *out_visible)
{
	*out_visible = false;

	if (!f->cursor.visible || base_w < 1.0f || base_h < 1.0f)
		return;

	RECT r;
	if (!get_monitor_rect(f, &r))
		return;

	float mw = (float)(r.right - r.left);
	float mh = (float)(r.bottom - r.top);
	if (mw < 1.0f || mh < 1.0f)
		return;

	float nx = ((float)f->cursor.cursor_pos.x - (float)r.left) / mw;
	float ny = ((float)f->cursor.cursor_pos.y - (float)r.top) / mh;
	if (nx < 0.0f || nx > 1.0f || ny < 0.0f || ny > 1.0f)
		return; /* cursor is outside the captured monitor */

	float tgt_x = nx * base_w;
	float tgt_y = ny * base_h;

	/* smoothing (frame-rate independent exponential easing) */
	if (!f->have_pos) {
		f->pos_x = f->prev_x = tgt_x;
		f->pos_y = f->prev_y = tgt_y;
		f->have_pos = true;
	} else if (f->smooth) {
		float a = 1.0f - expf(-f->smooth_speed * dt);
		f->pos_x += (tgt_x - f->pos_x) * a;
		f->pos_y += (tgt_y - f->pos_y) * a;
	} else {
		f->pos_x = tgt_x;
		f->pos_y = tgt_y;
	}

	/* tilt towards the movement direction (based on horizontal velocity) */
	float target_angle = 0.0f;
	if (f->rotate_enabled && dt > 0.0f) {
		float vx = (f->pos_x - f->prev_x) / dt;          /* px per second */
		float lean = (vx / base_w) * 100.0f * f->rotate_gain; /* normalized */
		target_angle = clampf(lean, -f->rotate_max, f->rotate_max);
	}
	/* ease the tilt towards its target */
	float ar = 1.0f - expf(-12.0f * dt);
	f->angle_deg += (target_angle - f->angle_deg) * ar;

	f->prev_x = f->pos_x;
	f->prev_y = f->pos_y;

	/* click detection + pulse */
	bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
	if (f->click_enabled && down && !f->btn_down) {
		uint64_t now = os_gettime_ns();
		bool dbl = (now - f->last_click_ns) < (uint64_t)GetDoubleClickTime() * 1000000ULL;
		f->last_click_ns = now;
		f->click_anim = 1.0f;
		f->click_strength = clampf(f->click_dip + (dbl ? f->dclick_extra : 0.0f), 0.0f, 0.9f);
	}
	f->btn_down = down;

	if (f->click_anim > 0.0f) {
		float dur = f->click_duration > 0.01f ? f->click_duration : 0.01f;
		f->click_anim -= dt / dur;
		if (f->click_anim < 0.0f)
			f->click_anim = 0.0f;
	}

	/* digital zoom-follow: ease the zoom level toward its target and keep the
	 * (clamped) zoom centered on the cursor; compute where the cursor overlay
	 * must be drawn over the zoomed image */
	float target_zoom = f->zoom_active ? f->zoom_factor : 1.0f;
	if (target_zoom < 1.0f)
		target_zoom = 1.0f;
	float za = 1.0f - expf(-f->zoom_speed * dt);
	f->zoom_level += (target_zoom - f->zoom_level) * za;
	if (fabsf(f->zoom_level - 1.0f) < 0.003f)
		f->zoom_level = 1.0f;

	float cnx = f->pos_x / base_w;
	float cny = f->pos_y / base_h;
	if (f->zoom_level > 1.0f) {
		float half = 0.5f / f->zoom_level;
		f->zoom_cx = clampf(cnx, half, 1.0f - half);
		f->zoom_cy = clampf(cny, half, 1.0f - half);
		f->draw_x = (0.5f + (cnx - f->zoom_cx) * f->zoom_level) * base_w;
		f->draw_y = (0.5f + (cny - f->zoom_cy) * f->zoom_level) * base_h;
	} else {
		f->zoom_cx = cnx;
		f->zoom_cy = cny;
		f->draw_x = f->pos_x;
		f->draw_y = f->pos_y;
	}

	*out_visible = true;
}

static void draw_cursor(struct cursor_fx *f)
{
	if (!f->cursor.texture)
		return;

	float cw = (float)gs_texture_get_width(f->cursor.texture);
	float ch = (float)gs_texture_get_height(f->cursor.texture);
	if (cw < 1.0f || ch < 1.0f)
		return;

	float scale = f->enlarge ? f->scale : 1.0f;
	if (f->click_enabled && f->click_anim > 0.0f)
		scale *= (1.0f - f->click_strength * f->click_anim);

	float angle = f->angle_deg * DEG2RAD;

	/* drop shadow (skipped for monochrome cursors: their shape is encoded via
	 * an invert blend, not the alpha channel the shadow shader relies on) */
	if (f->shadow && f->shadow_opacity > 0.0f && !f->cursor.monochrome) {
		struct vec2 texel;
		struct vec4 color;
		vec2_set(&texel, f->shadow_softness / cw, f->shadow_softness / ch);
		vec4_set(&color, 0.0f, 0.0f, 0.0f, 1.0f);

		gs_effect_set_texture(f->p_image, f->cursor.texture);
		gs_effect_set_vec2(f->p_texel, &texel);
		gs_effect_set_float(f->p_opacity, f->shadow_opacity);
		gs_effect_set_vec4(f->p_color, &color);

		gs_matrix_push();
		gs_matrix_translate3f(f->draw_x + f->shadow_offset_x, f->draw_y + f->shadow_offset_y, 0.0f);
		gs_matrix_rotaa4f(0.0f, 0.0f, -1.0f, angle);
		gs_matrix_scale3f(scale, scale, 1.0f);
		gs_matrix_translate3f(-(float)f->cursor.x_hotspot, -(float)f->cursor.y_hotspot, 0.0f);

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
		while (gs_effect_loop(f->shadow_effect, "Shadow"))
			gs_draw_sprite(f->cursor.texture, 0, (uint32_t)cw, (uint32_t)ch);
		gs_blend_state_pop();

		gs_matrix_pop();
	}

	/* the cursor itself */
	gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);

	gs_matrix_push();
	gs_matrix_translate3f(f->draw_x, f->draw_y, 0.0f);
	gs_matrix_rotaa4f(0.0f, 0.0f, -1.0f, angle);
	gs_matrix_scale3f(scale, scale, 1.0f);
	gs_matrix_translate3f(-(float)f->cursor.x_hotspot, -(float)f->cursor.y_hotspot, 0.0f);

	gs_blend_state_push();
	enum gs_blend_type blend = f->cursor.monochrome ? GS_BLEND_INVDSTCOLOR : GS_BLEND_SRCALPHA;
	gs_blend_function_separate(blend, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	while (gs_effect_loop(def, "Draw"))
		obs_source_draw(f->cursor.texture, 0, 0, 0, 0, false);
	gs_blend_state_pop();

	gs_matrix_pop();
}

static void cursor_fx_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);

	struct cursor_fx *f = data;
	obs_source_t *target = obs_filter_get_target(f->context);
	float base_w = target ? (float)obs_source_get_base_width(target) : 0.0f;
	float base_h = target ? (float)obs_source_get_base_height(target) : 0.0f;

	/* compute frame delta */
	uint64_t now = os_gettime_ns();
	float dt = f->last_ns ? (float)((now - f->last_ns) / 1000000000.0) : 0.0f;
	f->last_ns = now;
	if (dt > 0.1f)
		dt = 0.1f;

	/* capture the cursor (we are in a graphics context here) and update state */
	cursor_capture(&f->cursor);
	bool visible = false;
	cursor_fx_advance(f, dt, base_w, base_h, &visible);

	/* relay the parent image: zoomed (digital zoom-follow) or unchanged */
	if (f->zoom_level > 1.001f) {
		if (!obs_source_process_filter_begin(f->context, GS_RGBA, OBS_NO_DIRECT_RENDERING))
			return;
		struct vec2 center;
		vec2_set(&center, f->zoom_cx, f->zoom_cy);
		gs_effect_set_vec2(f->p_zoom_center, &center);
		gs_effect_set_float(f->p_zoom_amount, f->zoom_level);
		obs_source_process_filter_tech_end(f->context, f->shadow_effect, 0, 0, "Magnify");
	} else {
		if (!obs_source_process_filter_begin(f->context, GS_RGBA, OBS_ALLOW_DIRECT_RENDERING))
			return;
		obs_source_process_filter_end(f->context, obs_get_base_effect(OBS_EFFECT_DEFAULT), 0, 0);
	}

	/* draw the enhanced cursor on top, in the parent's pixel space */
	if (visible && !f->hidden)
		draw_cursor(f);
}

struct obs_source_info cursor_fx_filter = {
	.id = "cursor_fx_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO,
	.get_name = cursor_fx_get_name,
	.create = cursor_fx_create,
	.destroy = cursor_fx_destroy,
	.update = cursor_fx_update,
	.get_defaults = cursor_fx_defaults,
	.get_properties = cursor_fx_properties,
	.video_render = cursor_fx_render,
};

bool obs_module_load(void)
{
	obs_register_source(&cursor_fx_filter);
	blog(LOG_INFO, "[cursor-fx] loaded");
	return true;
}
