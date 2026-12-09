/*
 * Go Grid: an OBS video source that draws a Go (baduk / weiqi) board grid.
 *
 * Lines, star points and the background are drawn directly with libobs
 * graphics calls. Coordinate labels are rendered by OBS's own text source
 * (FreeType2 on macOS/Linux, GDI+ on Windows), one private child source per
 * distinct (text, color) pair, so the usual OBS font dialog works.
 */

#include <obs-module.h>
#include <graphics/vec4.h>
#include <util/threading.h>
#include <util/dstr.h>
#include <util/darray.h>
#include <plugin-support.h>

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

#define T_(s) obs_module_text(s)

enum side { SIDE_TOP, SIDE_BOTTOM, SIDE_LEFT, SIDE_RIGHT, SIDE_COUNT };

enum label_style { STYLE_LETTERS_NO_I, STYLE_LETTERS, STYLE_NUMBERS, STYLE_SGF, STYLE_CHINESE };

#define MAX_LABEL 64

enum preset { PRESET_CUSTOM, PRESET_WESTERN, PRESET_SINO, PRESET_SINO_FULL };

struct label_src {
	char text[MAX_LABEL];
	uint32_t color;
	obs_source_t *src;
};

/* One coordinate label to draw: where, and with which child source. */
struct label_item {
	int side;
	int pos; /* index inside the visible window, along the side */
	struct label_src *src; /* NULL: hidden by an override */
};

/* A user override rule, e.g. "top D = X #ff0000". */
struct override_rule {
	int target; /* 0 col, 1 row, 2..5 = SIDE_x + 2 */
	char key[MAX_LABEL];
	char text[MAX_LABEL];
	bool has_color;
	uint32_t color;
};

struct go_grid {
	obs_source_t *source;
	pthread_mutex_t mutex;

	int cols, rows;
	bool include[SIDE_COUNT];
	bool coords[SIDE_COUNT];
	int extent_cols, extent_rows;
	int col_style, row_style;
	bool rows_from_top;

	int cell_w, cell_h, pad;
	int gap[SIDE_COUNT]; /* label-to-board gap per side */
	int preset;
	float line_w, border_w, star_r;
	bool stars;
	bool grid_in_output, preview_grid;
	uint32_t line_color, bg_color, label_color, preview_bg;

	/* visible window, inclusive indices into the full board */
	int c0, c1, r0, r1;

	DARRAY(struct label_src *) pool;
	DARRAY(struct label_item) items;
	const char *text_id;
};

/* ------------------------------------------------------------------ */
/* Labels                                                              */
/* ------------------------------------------------------------------ */

static void letters_label(char *out, size_t n, int idx, const char *alphabet)
{
	int len = (int)strlen(alphabet);
	if (idx < len)
		snprintf(out, n, "%c", alphabet[idx]);
	else
		snprintf(out, n, "%c%c", alphabet[(idx / len - 1) % len], alphabet[idx % len]);
}

/* Chinese counting numerals for 1..99: 一 二 … 十 十一 … 二十 二十一 … */
static void chinese_label(char *out, size_t n, int v)
{
	static const char *d[] = {"", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
	if (v < 1 || v > 99)
		snprintf(out, n, "%d", v);
	else if (v < 10)
		snprintf(out, n, "%s", d[v]);
	else if (v < 20)
		snprintf(out, n, "十%s", d[v % 10]);
	else
		snprintf(out, n, "%s十%s", d[v / 10], d[v % 10]);
}

/* idx is zero-based. */
static void make_label(char *out, size_t n, int style, int idx)
{
	switch (style) {
	case STYLE_LETTERS_NO_I:
		letters_label(out, n, idx, "ABCDEFGHJKLMNOPQRSTUVWXYZ");
		break;
	case STYLE_LETTERS:
		letters_label(out, n, idx, "ABCDEFGHIJKLMNOPQRSTUVWXYZ");
		break;
	case STYLE_SGF:
		letters_label(out, n, idx, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
		break;
	case STYLE_CHINESE:
		chinese_label(out, n, idx + 1);
		break;
	default:
		snprintf(out, n, "%d", idx + 1);
		break;
	}
}

static const char *find_text_source_id(void)
{
	static const char *ids[] = {"text_ft2_source_v2", "text_gdiplus_v3", "text_gdiplus_v2", "text_gdiplus",
				    "text_ft2_source"};
	for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); i++)
		if (obs_get_source_output_flags(ids[i]))
			return ids[i];
	return NULL;
}

static void free_labels(struct go_grid *g)
{
	for (size_t i = 0; i < g->pool.num; i++) {
		struct label_src *l = g->pool.array[i];
		if (l->src) {
			obs_source_dec_active(l->src);
			obs_source_dec_showing(l->src);
			obs_source_release(l->src);
		}
		bfree(l);
	}
	da_clear(g->pool);
	da_clear(g->items);
}

static struct label_src *get_label_src(struct go_grid *g, const char *text, uint32_t color, obs_data_t *font)
{
	for (size_t i = 0; i < g->pool.num; i++) {
		struct label_src *l = g->pool.array[i];
		if (l->color == color && strcmp(l->text, text) == 0)
			return l;
	}
	if (!g->text_id)
		return NULL;

	obs_data_t *s = obs_data_create();
	obs_data_set_string(s, "text", text);
	obs_data_set_obj(s, "font", font);
	obs_data_set_int(s, "color", color);
	obs_data_set_int(s, "color1", color);
	obs_data_set_int(s, "color2", color);

	struct label_src *l = bzalloc(sizeof(*l));
	snprintf(l->text, sizeof(l->text), "%s", text);
	l->color = color;
	l->src = obs_source_create_private(g->text_id, "go-grid-label", s);
	obs_data_release(s);
	if (l->src) {
		obs_source_inc_showing(l->src);
		obs_source_inc_active(l->src);
	}
	da_push_back(g->pool, &l);
	return l;
}

/* ------------------------------------------------------------------ */
/* Override rules                                                      */
/* ------------------------------------------------------------------ */

static char *trim(char *s)
{
	while (*s == ' ' || *s == '\t')
		s++;
	char *e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
		*--e = 0;
	return s;
}

static bool parse_hex_color(const char *s, uint32_t *out)
{
	if (*s != '#' || strlen(s) != 7)
		return false;
	for (int i = 1; i < 7; i++)
		if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f') || (s[i] >= 'A' && s[i] <= 'F')))
			return false;
	unsigned v = (unsigned)strtoul(s + 1, NULL, 16);
	*out = 0xFF000000u | ((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF); /* RGB -> ABGR */
	return true;
}

static bool parse_rule(const char *line, struct override_rule *r)
{
	char buf[256];
	snprintf(buf, sizeof(buf), "%s", line);
	char *eq = strchr(buf, '=');
	if (!eq)
		return false;
	*eq = 0;
	char *lhs = trim(buf);
	char *rhs = trim(eq + 1);

	static const char *targets[] = {"col", "row", "top", "bottom", "left", "right"};
	char *sp = lhs;
	while (*sp && *sp != ' ' && *sp != '\t')
		sp++;
	if (!*sp)
		return false;
	*sp = 0;
	char *key = trim(sp + 1);
	r->target = -1;
	for (int i = 0; i < 6; i++)
		if (astrcmpi(lhs, targets[i]) == 0)
			r->target = i;
	if (r->target < 0 || !*key)
		return false;
	snprintf(r->key, sizeof(r->key), "%s", key);

	r->has_color = false;
	char *hash = strrchr(rhs, '#');
	if (hash && (hash == rhs || hash[-1] == ' ' || hash[-1] == '\t') && parse_hex_color(hash, &r->color)) {
		r->has_color = true;
		*hash = 0;
		rhs = trim(rhs);
	}
	snprintf(r->text, sizeof(r->text), "%s", rhs);
	return true;
}

static bool rule_applies(const struct override_rule *r, int side, const char *label)
{
	bool is_col_side = side == SIDE_TOP || side == SIDE_BOTTOM;
	bool ok = (r->target == 0 && is_col_side) || (r->target == 1 && !is_col_side) || (r->target == side + 2);
	return ok && astrcmpi(r->key, label) == 0;
}

/* ------------------------------------------------------------------ */
/* Settings                                                            */
/* ------------------------------------------------------------------ */

static void window_axis(int n, bool low, bool high, int extent, int *a, int *b)
{
	if (extent > n)
		extent = n;
	if (low && high) {
		*a = 0;
		*b = n - 1;
	} else if (low) {
		*a = 0;
		*b = extent - 1;
	} else if (high) {
		*a = n - extent;
		*b = n - 1;
	} else {
		*a = (n - extent) / 2;
		*b = *a + extent - 1;
	}
}

static void go_grid_update(void *data, obs_data_t *settings)
{
	struct go_grid *g = data;
	pthread_mutex_lock(&g->mutex);

	g->cols = (int)obs_data_get_int(settings, "cols");
	g->rows = (int)obs_data_get_int(settings, "rows");
	g->include[SIDE_TOP] = obs_data_get_bool(settings, "inc_top");
	g->include[SIDE_BOTTOM] = obs_data_get_bool(settings, "inc_bottom");
	g->include[SIDE_LEFT] = obs_data_get_bool(settings, "inc_left");
	g->include[SIDE_RIGHT] = obs_data_get_bool(settings, "inc_right");
	g->coords[SIDE_TOP] = obs_data_get_bool(settings, "coord_top");
	g->coords[SIDE_BOTTOM] = obs_data_get_bool(settings, "coord_bottom");
	g->coords[SIDE_LEFT] = obs_data_get_bool(settings, "coord_left");
	g->coords[SIDE_RIGHT] = obs_data_get_bool(settings, "coord_right");
	g->extent_cols = (int)obs_data_get_int(settings, "extent_cols");
	g->extent_rows = (int)obs_data_get_int(settings, "extent_rows");
	g->col_style = (int)obs_data_get_int(settings, "col_style");
	g->row_style = (int)obs_data_get_int(settings, "row_style");
	g->rows_from_top = obs_data_get_bool(settings, "rows_from_top");
	g->cell_w = (int)obs_data_get_int(settings, "cell_w");
	g->cell_h = (int)obs_data_get_int(settings, "cell_h");
	g->pad = (int)obs_data_get_int(settings, "pad");
	static const char *const gap_keys[SIDE_COUNT] = {"gap_top", "gap_bottom", "gap_left", "gap_right"};
	for (int i = 0; i < SIDE_COUNT; i++) {
		/* scenes saved before the per-side gaps used a single "gap" */
		const bool legacy = obs_data_has_user_value(settings, "gap") &&
				    !obs_data_has_user_value(settings, gap_keys[i]);
		g->gap[i] = (int)obs_data_get_int(settings, legacy ? "gap" : gap_keys[i]);
	}
	g->line_w = (float)obs_data_get_double(settings, "line_w");
	g->border_w = (float)obs_data_get_double(settings, "border_w");
	g->star_r = (float)obs_data_get_double(settings, "star_r");
	g->stars = obs_data_get_bool(settings, "stars");
	g->grid_in_output = obs_data_get_bool(settings, "grid_in_output");
	g->preview_grid = obs_data_get_bool(settings, "preview_grid");
	g->line_color = (uint32_t)obs_data_get_int(settings, "line_color");
	g->bg_color = (uint32_t)obs_data_get_int(settings, "bg_color");
	g->label_color = (uint32_t)obs_data_get_int(settings, "label_color");
	g->preview_bg = (uint32_t)obs_data_get_int(settings, "preview_bg");

	window_axis(g->cols, g->include[SIDE_LEFT], g->include[SIDE_RIGHT], g->extent_cols, &g->c0, &g->c1);
	window_axis(g->rows, g->include[SIDE_TOP], g->include[SIDE_BOTTOM], g->extent_rows, &g->r0, &g->r1);

	/* override rules */
	DARRAY(struct override_rule) rules;
	da_init(rules);
	obs_data_array_t *arr = obs_data_get_array(settings, "overrides");
	size_t n = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *it = obs_data_array_item(arr, i);
		struct override_rule r;
		memset(&r, 0, sizeof(r));
		if (parse_rule(obs_data_get_string(it, "value"), &r))
			da_push_back(rules, &r);
		else
			obs_log(LOG_DEBUG, "ignoring invalid override: '%s'", obs_data_get_string(it, "value"));
		obs_data_release(it);
	}
	obs_data_array_release(arr);

	/* rebuild label sources */
	free_labels(g);
	obs_data_t *font = obs_data_get_obj(settings, "font");

	for (int side = 0; side < SIDE_COUNT; side++) {
		if (!g->coords[side])
			continue;
		bool col_side = side == SIDE_TOP || side == SIDE_BOTTOM;
		int a = col_side ? g->c0 : g->r0, b = col_side ? g->c1 : g->r1;
		for (int i = a; i <= b; i++) {
			char label[MAX_LABEL];
			if (col_side)
				make_label(label, sizeof(label), g->col_style, i);
			else
				make_label(label, sizeof(label), g->row_style,
					   g->rows_from_top ? i : g->rows - 1 - i);

			const char *text = label;
			uint32_t color = g->label_color;
			for (size_t k = 0; k < rules.num; k++) {
				if (rule_applies(&rules.array[k], side, label)) {
					text = rules.array[k].text;
					if (rules.array[k].has_color)
						color = rules.array[k].color;
					else
						color = g->label_color;
				}
			}
			struct label_item item = {.side = side, .pos = i - a, .src = NULL};
			if (*text)
				item.src = get_label_src(g, text, color, font);
			da_push_back(g->items, &item);
		}
	}
	obs_data_release(font);
	da_free(rules);
	pthread_mutex_unlock(&g->mutex);
}

static void go_grid_defaults(obs_data_t *s)
{
	obs_data_set_default_int(s, "cols", 19);
	obs_data_set_default_int(s, "rows", 19);
	obs_data_set_default_bool(s, "inc_top", true);
	obs_data_set_default_bool(s, "inc_bottom", true);
	obs_data_set_default_bool(s, "inc_left", true);
	obs_data_set_default_bool(s, "inc_right", true);
	obs_data_set_default_int(s, "extent_cols", 10);
	obs_data_set_default_int(s, "extent_rows", 10);
	obs_data_set_default_bool(s, "coord_top", false);
	obs_data_set_default_bool(s, "coord_bottom", true);
	obs_data_set_default_bool(s, "coord_left", true);
	obs_data_set_default_bool(s, "coord_right", false);
	obs_data_set_default_int(s, "col_style", STYLE_LETTERS_NO_I);
	obs_data_set_default_int(s, "row_style", STYLE_NUMBERS);
	obs_data_set_default_bool(s, "rows_from_top", false);
	obs_data_set_default_int(s, "preset", PRESET_CUSTOM);
	obs_data_set_default_int(s, "cell_w", 40);
	obs_data_set_default_int(s, "cell_h", 40);
	obs_data_set_default_int(s, "pad", 8);
	obs_data_set_default_int(s, "gap_top", 6);
	obs_data_set_default_int(s, "gap_bottom", 6);
	obs_data_set_default_int(s, "gap_left", 6);
	obs_data_set_default_int(s, "gap_right", 6);
	obs_data_set_default_double(s, "line_w", 2.0);
	obs_data_set_default_double(s, "border_w", 4.0);
	obs_data_set_default_double(s, "star_r", 5.0);
	obs_data_set_default_bool(s, "stars", true);
	obs_data_set_default_int(s, "line_color", 0xFF000000);
	obs_data_set_default_int(s, "bg_color", 0xFF60B0E0); /* wood, ABGR */
	obs_data_set_default_bool(s, "grid_in_output", false);
	obs_data_set_default_bool(s, "preview_grid", true);
	obs_data_set_default_int(s, "preview_bg", 0xFFCCCCCC); /* light gray, ABGR */
	obs_data_set_default_int(s, "label_color", 0xFF000000);

	obs_data_t *font = obs_data_create();
	obs_data_set_default_string(font, "face", "Arial");
	obs_data_set_default_string(font, "style", "Regular");
	obs_data_set_default_int(font, "size", 24);
	obs_data_set_default_int(font, "flags", 0);
	obs_data_set_default_obj(s, "font", font);
	obs_data_release(font);
}

static void set_coords(obs_data_t *s, bool top, bool bottom, bool left, bool right)
{
	obs_data_set_bool(s, "coord_top", top);
	obs_data_set_bool(s, "coord_bottom", bottom);
	obs_data_set_bool(s, "coord_left", left);
	obs_data_set_bool(s, "coord_right", right);
}

/* Selecting a preset rewrites the coordinate settings; tweak them afterwards freely. */
static bool preset_modified(void *priv, obs_properties_t *props, obs_property_t *prop, obs_data_t *s)
{
	UNUSED_PARAMETER(priv);
	UNUSED_PARAMETER(props);
	UNUSED_PARAMETER(prop);
	switch ((int)obs_data_get_int(s, "preset")) {
	case PRESET_WESTERN:
		obs_data_set_int(s, "col_style", STYLE_LETTERS_NO_I);
		obs_data_set_int(s, "row_style", STYLE_NUMBERS);
		obs_data_set_bool(s, "rows_from_top", false);
		set_coords(s, false, true, true, false);
		break;
	case PRESET_SINO: /* Arabic columns on top, Chinese numeral rows on the left, counted from the top */
		obs_data_set_int(s, "col_style", STYLE_NUMBERS);
		obs_data_set_int(s, "row_style", STYLE_CHINESE);
		obs_data_set_bool(s, "rows_from_top", true);
		set_coords(s, true, false, true, false);
		break;
	case PRESET_SINO_FULL: /* Chinese numerals on both axes */
		obs_data_set_int(s, "col_style", STYLE_CHINESE);
		obs_data_set_int(s, "row_style", STYLE_CHINESE);
		obs_data_set_bool(s, "rows_from_top", true);
		set_coords(s, true, false, true, false);
		break;
	default:
		return false;
	}
	return true;
}

static obs_properties_t *go_grid_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *p = obs_properties_create();
	obs_property_t *l;

	obs_properties_t *board = obs_properties_create();
	obs_properties_add_int_slider(board, "cols", T_("GoGrid.Columns"), 2, 52, 1);
	obs_properties_add_int_slider(board, "rows", T_("GoGrid.Rows"), 2, 52, 1);
	obs_properties_add_group(p, "g_board", T_("GoGrid.Board"), OBS_GROUP_NORMAL, board);

	obs_properties_t *sides = obs_properties_create();
	obs_properties_add_bool(sides, "inc_top", T_("GoGrid.Sides.Top"));
	obs_properties_add_bool(sides, "inc_bottom", T_("GoGrid.Sides.Bottom"));
	obs_properties_add_bool(sides, "inc_left", T_("GoGrid.Sides.Left"));
	obs_properties_add_bool(sides, "inc_right", T_("GoGrid.Sides.Right"));
	obs_properties_add_int_slider(sides, "extent_cols", T_("GoGrid.Sides.ExtentCols"), 2, 52, 1);
	obs_properties_add_int_slider(sides, "extent_rows", T_("GoGrid.Sides.ExtentRows"), 2, 52, 1);
	obs_properties_add_group(p, "g_sides", T_("GoGrid.Sides"), OBS_GROUP_NORMAL, sides);

	obs_properties_t *co = obs_properties_create();
	l = obs_properties_add_list(co, "preset", T_("GoGrid.Preset"), OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(l, T_("GoGrid.Preset.Custom"), PRESET_CUSTOM);
	obs_property_list_add_int(l, T_("GoGrid.Preset.Western"), PRESET_WESTERN);
	obs_property_list_add_int(l, T_("GoGrid.Preset.Sino"), PRESET_SINO);
	obs_property_list_add_int(l, T_("GoGrid.Preset.SinoFull"), PRESET_SINO_FULL);
	obs_property_set_modified_callback2(l, preset_modified, NULL);
	obs_properties_add_bool(co, "coord_top", T_("GoGrid.Coords.Top"));
	obs_properties_add_bool(co, "coord_bottom", T_("GoGrid.Coords.Bottom"));
	obs_properties_add_bool(co, "coord_left", T_("GoGrid.Coords.Left"));
	obs_properties_add_bool(co, "coord_right", T_("GoGrid.Coords.Right"));
	l = obs_properties_add_list(co, "col_style", T_("GoGrid.Coords.ColStyle"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(l, T_("GoGrid.Style.LettersNoI"), STYLE_LETTERS_NO_I);
	obs_property_list_add_int(l, T_("GoGrid.Style.Letters"), STYLE_LETTERS);
	obs_property_list_add_int(l, T_("GoGrid.Style.Numbers"), STYLE_NUMBERS);
	obs_property_list_add_int(l, T_("GoGrid.Style.Sgf"), STYLE_SGF);
	obs_property_list_add_int(l, T_("GoGrid.Style.Chinese"), STYLE_CHINESE);
	l = obs_properties_add_list(co, "row_style", T_("GoGrid.Coords.RowStyle"), OBS_COMBO_TYPE_LIST,
				    OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(l, T_("GoGrid.Style.Numbers"), STYLE_NUMBERS);
	obs_property_list_add_int(l, T_("GoGrid.Style.LettersNoI"), STYLE_LETTERS_NO_I);
	obs_property_list_add_int(l, T_("GoGrid.Style.Letters"), STYLE_LETTERS);
	obs_property_list_add_int(l, T_("GoGrid.Style.Sgf"), STYLE_SGF);
	obs_property_list_add_int(l, T_("GoGrid.Style.Chinese"), STYLE_CHINESE);
	obs_properties_add_bool(co, "rows_from_top", T_("GoGrid.Coords.RowsFromTop"));
	obs_properties_add_font(co, "font", T_("GoGrid.Font"));
	obs_properties_add_color_alpha(co, "label_color", T_("GoGrid.LabelColor"));
	obs_properties_add_int(co, "gap_top", T_("GoGrid.LabelGap.Top"), 0, 200, 1);
	obs_properties_add_int(co, "gap_bottom", T_("GoGrid.LabelGap.Bottom"), 0, 200, 1);
	obs_properties_add_int(co, "gap_left", T_("GoGrid.LabelGap.Left"), 0, 200, 1);
	obs_properties_add_int(co, "gap_right", T_("GoGrid.LabelGap.Right"), 0, 200, 1);
	obs_properties_add_group(p, "g_coords", T_("GoGrid.Coords"), OBS_GROUP_NORMAL, co);

	obs_properties_t *ov = obs_properties_create();
	l = obs_properties_add_text(ov, "overrides_help", T_("GoGrid.Overrides.Help"), OBS_TEXT_INFO);
	UNUSED_PARAMETER(l);
	obs_properties_add_editable_list(ov, "overrides", T_("GoGrid.Overrides"), OBS_EDITABLE_LIST_TYPE_STRINGS, NULL,
					 NULL);
	obs_properties_add_group(p, "g_overrides", T_("GoGrid.Overrides"), OBS_GROUP_NORMAL, ov);

	obs_properties_t *ap = obs_properties_create();
	obs_properties_add_int(ap, "cell_w", T_("GoGrid.CellWidth"), 8, 400, 1);
	obs_properties_add_int(ap, "cell_h", T_("GoGrid.CellHeight"), 8, 400, 1);
	obs_properties_add_float_slider(ap, "line_w", T_("GoGrid.LineWidth"), 0.5, 20.0, 0.5);
	obs_properties_add_float_slider(ap, "border_w", T_("GoGrid.BorderWidth"), 0.5, 20.0, 0.5);
	obs_properties_add_bool(ap, "stars", T_("GoGrid.Stars"));
	obs_properties_add_float_slider(ap, "star_r", T_("GoGrid.StarSize"), 1.0, 30.0, 0.5);
	obs_properties_add_int(ap, "pad", T_("GoGrid.Padding"), 0, 200, 1);
	obs_properties_add_color_alpha(ap, "line_color", T_("GoGrid.LineColor"));
	obs_properties_add_color_alpha(ap, "bg_color", T_("GoGrid.BgColor"));
	obs_properties_add_bool(ap, "preview_grid", T_("GoGrid.PreviewGrid"));
	obs_properties_add_color_alpha(ap, "preview_bg", T_("GoGrid.PreviewBgColor"));
	obs_properties_add_bool(ap, "grid_in_output", T_("GoGrid.GridInOutput"));
	obs_properties_add_group(p, "g_appearance", T_("GoGrid.Appearance"), OBS_GROUP_NORMAL, ap);

	return p;
}

/* ------------------------------------------------------------------ */
/* Layout                                                              */
/* ------------------------------------------------------------------ */

/*
 * A text source's box has more empty space above the digits than below
 * them, so centering the box puts the digits slightly below the line they
 * label. Measured at about 10% of the box height; shift side labels up.
 */
#define DIGIT_DROP 0.1f

struct layout {
	float x0, y0;       /* position of the first visible grid line crossing */
	float gw, gh;       /* span between first and last visible line */
	float bl, br, bt, bb; /* bleed beyond the outer lines */
	float w, h;         /* total source size */
	float label_h;
	float label_w[SIDE_COUNT];
};

static void compute_layout(struct go_grid *g, struct layout *L)
{
	memset(L, 0, sizeof(*L));
	float cw = (float)g->cell_w, ch = (float)g->cell_h;
	float edge = fmaxf(g->line_w, g->border_w) / 2.0f;
	L->bl = g->include[SIDE_LEFT] ? edge : cw * 0.5f;
	L->br = g->include[SIDE_RIGHT] ? edge : cw * 0.5f;
	L->bt = g->include[SIDE_TOP] ? edge : ch * 0.5f;
	L->bb = g->include[SIDE_BOTTOM] ? edge : ch * 0.5f;
	L->gw = (float)(g->c1 - g->c0) * cw;
	L->gh = (float)(g->r1 - g->r0) * ch;

	for (size_t i = 0; i < g->items.num; i++) {
		struct label_item *it = &g->items.array[i];
		if (!it->src || !it->src->src)
			continue;
		float w = (float)obs_source_get_width(it->src->src);
		float h = (float)obs_source_get_height(it->src->src);
		if (h > L->label_h)
			L->label_h = h;
		if (w > L->label_w[it->side])
			L->label_w[it->side] = w;
	}
	/* Keep the margin when every label of a side is hidden, but a side exists. */
	float mt = g->coords[SIDE_TOP] ? L->label_h + g->gap[SIDE_TOP] : 0;
	float mb = g->coords[SIDE_BOTTOM] ? L->label_h + g->gap[SIDE_BOTTOM] : 0;
	float ml = g->coords[SIDE_LEFT] ? L->label_w[SIDE_LEFT] + g->gap[SIDE_LEFT] : 0;
	float mr = g->coords[SIDE_RIGHT] ? L->label_w[SIDE_RIGHT] + g->gap[SIDE_RIGHT] : 0;

	L->x0 = g->pad + ml + L->bl;
	L->y0 = g->pad + mt + L->bt;
	L->w = L->x0 + L->gw + L->br + mr + g->pad;
	L->h = L->y0 + L->gh + L->bb + mb + g->pad;
	L->w = ceilf(L->w);
	L->h = ceilf(L->h);
}

/* ------------------------------------------------------------------ */
/* Rendering                                                           */
/* ------------------------------------------------------------------ */

/* OBS may be rendering in linear sRGB (e.g. the properties preview) */
static void set_color(struct vec4 *c, uint32_t abgr)
{
	if (gs_get_linear_srgb())
		vec4_from_rgba_srgb(c, abgr);
	else
		vec4_from_rgba(c, abgr);
}

static void draw_rect(gs_effect_t *solid, gs_eparam_t *colorp, uint32_t abgr, float x, float y, float w, float h)
{
	if (w <= 0 || h <= 0)
		return;
	struct vec4 c;
	set_color(&c, abgr);
	gs_effect_set_vec4(colorp, &c);
	while (gs_effect_loop(solid, "Solid")) {
		gs_matrix_push();
		gs_matrix_translate3f(x, y, 0.0f);
		gs_draw_sprite(NULL, 0, (uint32_t)ceilf(w), (uint32_t)ceilf(h));
		gs_matrix_pop();
	}
}

static void draw_line_h(gs_effect_t *s, gs_eparam_t *cp, uint32_t col, float x0, float x1, float y, float t)
{
	draw_rect(s, cp, col, floorf(x0), roundf(y - t / 2), ceilf(x1) - floorf(x0), t);
}

static void draw_line_v(gs_effect_t *s, gs_eparam_t *cp, uint32_t col, float x, float y0, float y1, float t)
{
	draw_rect(s, cp, col, roundf(x - t / 2), floorf(y0), t, ceilf(y1) - floorf(y0));
}

static void star_indices(int n, int *out, int *count)
{
	*count = 0;
	if (n < 7)
		return;
	int near_i = n >= 13 ? 3 : 2;
	out[(*count)++] = near_i;
	if (n >= 9 && (n % 2) == 1)
		out[(*count)++] = (n - 1) / 2;
	out[(*count)++] = n - 1 - near_i;
}

/*
 * True when the source is being drawn straight into an editing display (the
 * properties preview, projectors) rather than into the program canvas or an
 * intermediate texture. The program canvas and filter/scene textures always
 * set a viewport that covers the whole render target, while the properties
 * preview letterboxes the source inside the display, so a viewport smaller
 * than the target means "preview". (Checking for a missing render target
 * does not work: macOS gives swapchains a texture.)
 */
static bool drawn_in_preview(void)
{
	struct gs_rect vp;
	gs_get_viewport(&vp);
	gs_texture_t *rt = gs_get_render_target();
	uint32_t tw = rt ? gs_texture_get_width(rt) : gs_get_width();
	uint32_t th = rt ? gs_texture_get_height(rt) : gs_get_height();
	bool preview = vp.x != 0 || vp.y != 0 || (uint32_t)vp.cx != tw || (uint32_t)vp.cy != th;
	return preview;
}

static void go_grid_render(void *data, gs_effect_t *effect)
{
	UNUSED_PARAMETER(effect);
	struct go_grid *g = data;
	pthread_mutex_lock(&g->mutex);

	struct layout L;
	compute_layout(g, &L);

	const bool prev_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(gs_get_linear_srgb());

	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *colorp = gs_effect_get_param_by_name(solid, "color");
	float cw = (float)g->cell_w, ch = (float)g->cell_h;

	/*
	 * The grid (background, lines, star points) is a guide for editing: it
	 * is drawn in the preview, and in the output only if asked for. The
	 * coordinate labels are always drawn.
	 */
	const bool in_preview = drawn_in_preview();
	const bool draw_grid = (in_preview && g->preview_grid) || g->grid_in_output;

	/* Preview-only backdrop, see drawn_in_preview(). */
	if ((g->preview_bg >> 24) && in_preview)
		draw_rect(solid, colorp, g->preview_bg, 0, 0, L.w, L.h);

	/* background */
	if (draw_grid)
		draw_rect(solid, colorp, g->bg_color, 0, 0, L.w, L.h);

	float xl = L.x0 - L.bl, xr = L.x0 + L.gw + L.br;
	float yt = L.y0 - L.bt, yb = L.y0 + L.gh + L.bb;

	/* vertical lines */
	for (int c = g->c0; draw_grid && c <= g->c1; c++) {
		bool edge = (c == 0 && g->include[SIDE_LEFT]) || (c == g->cols - 1 && g->include[SIDE_RIGHT]);
		draw_line_v(solid, colorp, g->line_color, L.x0 + (c - g->c0) * cw, yt, yb,
			    edge ? g->border_w : g->line_w);
	}
	/* horizontal lines */
	for (int r = g->r0; draw_grid && r <= g->r1; r++) {
		bool edge = (r == 0 && g->include[SIDE_TOP]) || (r == g->rows - 1 && g->include[SIDE_BOTTOM]);
		draw_line_h(solid, colorp, g->line_color, xl, xr, L.y0 + (r - g->r0) * ch,
			    edge ? g->border_w : g->line_w);
	}

	/* star points */
	if (draw_grid && g->stars && g->star_r > 0.0f) {
		int sx[3], sy[3], nx, ny;
		star_indices(g->cols, sx, &nx);
		star_indices(g->rows, sy, &ny);

		const int seg = 32;
		gs_render_start(true);
		for (int i = 0; i < seg; i++) {
			float a0 = (float)i / seg * 6.2831853f, a1 = (float)(i + 1) / seg * 6.2831853f;
			gs_vertex2f(0.0f, 0.0f);
			gs_vertex2f(cosf(a0), sinf(a0));
			gs_vertex2f(cosf(a1), sinf(a1));
		}
		gs_vertbuffer_t *vb = gs_render_save();

		struct vec4 c;
		set_color(&c, g->line_color);
		gs_effect_set_vec4(colorp, &c);
		while (gs_effect_loop(solid, "Solid")) {
			gs_load_vertexbuffer(vb);
			for (int i = 0; i < nx; i++) {
				for (int j = 0; j < ny; j++) {
					if (sx[i] < g->c0 || sx[i] > g->c1 || sy[j] < g->r0 || sy[j] > g->r1)
						continue;
					gs_matrix_push();
					gs_matrix_translate3f(L.x0 + (sx[i] - g->c0) * cw,
							      L.y0 + (sy[j] - g->r0) * ch, 0.0f);
					gs_matrix_scale3f(g->star_r, g->star_r, 1.0f);
					gs_draw(GS_TRIS, 0, 0);
					gs_matrix_pop();
				}
			}
		}
		gs_vertexbuffer_destroy(vb);
	}

	/* coordinates */
	for (size_t i = 0; i < g->items.num; i++) {
		struct label_item *it = &g->items.array[i];
		if (!it->src || !it->src->src)
			continue;
		float w = (float)obs_source_get_width(it->src->src);
		float h = (float)obs_source_get_height(it->src->src);
		if (w <= 0 || h <= 0)
			continue;
		float cx, cy;
		switch (it->side) {
		case SIDE_TOP:
			cx = L.x0 + it->pos * cw;
			cy = g->pad + L.label_h / 2;
			break;
		case SIDE_BOTTOM:
			cx = L.x0 + it->pos * cw;
			cy = L.h - g->pad - L.label_h / 2;
			break;
		case SIDE_LEFT:
			cx = g->pad + L.label_w[SIDE_LEFT] / 2;
			cy = L.y0 + it->pos * ch - h * DIGIT_DROP;
			break;
		default:
			cx = L.w - g->pad - L.label_w[SIDE_RIGHT] / 2;
			cy = L.y0 + it->pos * ch - h * DIGIT_DROP;
			break;
		}
		gs_matrix_push();
		gs_matrix_translate3f(roundf(cx - w / 2), roundf(cy - h / 2), 0.0f);
		obs_source_video_render(it->src->src);
		gs_matrix_pop();
	}

	gs_enable_framebuffer_srgb(prev_srgb);
	pthread_mutex_unlock(&g->mutex);
}

static uint32_t go_grid_width(void *data)
{
	struct go_grid *g = data;
	struct layout L;
	pthread_mutex_lock(&g->mutex);
	compute_layout(g, &L);
	pthread_mutex_unlock(&g->mutex);
	return (uint32_t)L.w;
}

static uint32_t go_grid_height(void *data)
{
	struct go_grid *g = data;
	struct layout L;
	pthread_mutex_lock(&g->mutex);
	compute_layout(g, &L);
	pthread_mutex_unlock(&g->mutex);
	return (uint32_t)L.h;
}

static const char *go_grid_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return T_("GoGrid");
}

static void *go_grid_create(obs_data_t *settings, obs_source_t *source)
{
	struct go_grid *g = bzalloc(sizeof(*g));
	g->source = source;
	g->text_id = find_text_source_id();
	if (!g->text_id)
		obs_log(LOG_WARNING, "no text source available; coordinates will not be drawn");
	pthread_mutex_init(&g->mutex, NULL);
	da_init(g->pool);
	da_init(g->items);
	go_grid_update(g, settings);
	return g;
}

static void go_grid_destroy(void *data)
{
	struct go_grid *g = data;
	free_labels(g);
	da_free(g->pool);
	da_free(g->items);
	pthread_mutex_destroy(&g->mutex);
	bfree(g);
}

struct obs_source_info go_grid_source_info = {
	.id = "go_grid_source",
	.type = OBS_SOURCE_TYPE_INPUT,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW,
	.get_name = go_grid_name,
	.create = go_grid_create,
	.destroy = go_grid_destroy,
	.update = go_grid_update,
	.get_defaults = go_grid_defaults,
	.get_properties = go_grid_properties,
	.get_width = go_grid_width,
	.get_height = go_grid_height,
	.video_render = go_grid_render,
	.icon_type = OBS_ICON_TYPE_CUSTOM,
};
