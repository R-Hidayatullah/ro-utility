#pragma once

#include <windows.h>
#include <commctrl.h>

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "grf/grf_archive.h"
#include "render/model_view.h"
#include "sprite/sprite.h"

// One node of the folder tree rebuilt from the archive's flat path list.
struct DirNode {
    std::wstring              name;
    std::wstring              full_path;   // backslash-separated, no trailing slash
    int                       parent = -1;
    std::vector<int>          children;
    std::vector<std::uint32_t> files;      // indices into Archive::entries()
    HTREEITEM                 item = nullptr;
};

class AppWindow {
public:
    static bool register_classes(HINSTANCE instance);
    bool create(HINSTANCE instance, int show_cmd);

    HWND handle() const noexcept { return hwnd_; }

    // Opens an archive straight away, for a path given on the command line.
    void open_path(const std::wstring& path);
    HACCEL accelerators() const noexcept { return accel_; }

private:
    static LRESULT CALLBACK wnd_proc(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK preview_proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle_message(UINT msg, WPARAM wp, LPARAM lp);

    // --- setup ---------------------------------------------------------
    void on_create();
    void layout();
    void apply_font_to_children();

    // --- archive lifecycle ---------------------------------------------
    void prompt_open();
    void open_archive(const std::wstring& path);
    void close_archive();
    void build_tree();
    void populate_tree_recursive(int node, HTREEITEM parent);

    // --- list view ------------------------------------------------------
    void refresh_view();
    void collect_files(int node, bool recursive, std::vector<std::uint32_t>& out) const;
    void sort_view(int column);
    void apply_filter(std::vector<std::uint32_t>& indices) const;
    const grf::Entry* entry_at_view(int index) const;
    std::wstring column_text(const grf::Entry& e, int column) const;

    // --- selection / preview -------------------------------------------
    void on_selection_changed();
    void update_preview();
    // The preview pane is a three-tab notebook: rendered view, parsed fields,
    // raw bytes. Each entry decides which tab is worth opening on.
    enum PreviewTab { TAB_VIEW = 0, TAB_PARSED = 1, TAB_HEX = 2 };
    void create_preview_children();
    void layout_preview(const RECT& area);
    void select_preview_tab(int tab);
    void refresh_preview_tab();
    void build_hex_dump();
    void keep_raw_for_hex(const std::vector<std::uint8_t>& data);
    void finish_preview();
    void on_preview_command(int id);
    // Returns true when `data` was an RSM the 3D view took over.
    bool show_model_preview(const std::vector<std::uint8_t>& data);
    void hide_model_view();

    // --- media previews (app_window_media.cpp) --------------------------
    bool show_sprite_preview(const grf::Entry& entry, const std::vector<std::uint8_t>& data);
    bool show_palette_preview(const std::vector<std::uint8_t>& data);
    bool show_imf_preview(const std::vector<std::uint8_t>& data);
    bool show_audio_preview(const std::vector<std::uint8_t>& data);
    bool show_lua_preview(const std::vector<std::uint8_t>& data);
    bool show_granny_preview(const std::vector<std::uint8_t>& data);
    bool show_str_preview(const std::vector<std::uint8_t>& data);
    bool show_map_preview(const std::vector<std::uint8_t>& data,
                          const std::wstring& ext);
    bool show_world_preview(const grf::Entry& entry, const std::vector<std::uint8_t>& data);
    void play_preview_audio();
    void play_motion_sound();
    void update_sprite_frame();
    void advance_sprite_frame();
    void restart_sprite_timer();
    void toggle_sprite_playback();
    void next_sprite_action(int delta);
    void stop_sprite();
    HBITMAP make_preview_bitmap(const std::uint8_t* rgba, int w, int h);
    void paint_preview(HDC dc, const RECT& rc);
    void clear_preview();

    // --- actions ---------------------------------------------------------
    void extract_selected();
    void extract_current_folder();
    void extract_all();
    void extract_indices(const std::vector<std::uint32_t>& indices, const std::wstring& title);
    void copy_selected_paths();
    void select_all();
    void show_about();
    void toggle_preview();
    void toggle_recursive();

    // --- helpers ---------------------------------------------------------
    void set_status(int part, const std::wstring& text);
    void update_status_counts();
    std::vector<std::uint32_t> selected_indices() const;
    bool begin_splitter_drag(POINT pt);
    void update_splitter_drag(POINT pt);

    HINSTANCE instance_ = nullptr;
    HWND hwnd_      = nullptr;
    HWND tree_      = nullptr;
    HWND list_      = nullptr;
    HWND status_    = nullptr;
    HWND filter_    = nullptr;
    HWND filter_label_ = nullptr;
    HWND preview_       = nullptr;   // owner-drawn surface for the View tab
    HWND preview_tabs_  = nullptr;
    HWND preview_edit_  = nullptr;   // read-only text for Parsed and Hex
    HWND preview_play_  = nullptr;
    HWND preview_stop_  = nullptr;
    render::ModelView model_view_;
    bool  model_shown_ = false;
    HMENU menu_     = nullptr;
    HACCEL accel_   = nullptr;
    HFONT font_     = nullptr;
    HFONT mono_font_ = nullptr;

    grf::Archive archive_;
    std::vector<DirNode> dirs_;
    std::unordered_map<std::wstring, int> dir_lookup_;

    std::vector<std::uint32_t> view_;      // entry indices currently listed
    int  current_dir_ = -1;
    std::wstring filter_text_;
    int  sort_column_ = 0;
    bool sort_ascending_ = true;
    bool recursive_ = false;
    bool preview_visible_ = true;

    // Preview state
    int          preview_entry_ = -1;
    int          preview_tab_ = TAB_PARSED;
    std::wstring preview_info_;    // header block, shown on every tab
    std::wstring preview_text_;    // caption under the rendered view
    std::wstring preview_parsed_;  // format-specific field dump
    std::wstring preview_hex_;     // built lazily when the Hex tab opens
    std::vector<std::uint8_t> preview_raw_;  // bounded copy backing the hex view
    bool         preview_has_view_ = false;  // something to show on the View tab
    HBITMAP      preview_bitmap_ = nullptr;
    int          preview_bmp_w_ = 0;
    int          preview_bmp_h_ = 0;
    // Sprites and palettes are pixel art: scale them up, and with hard edges.
    bool         preview_pixelated_ = false;

    // Sprite / animation preview
    static constexpr UINT_PTR kSpriteTimerId = 1;
    spr::Sprite  sprite_;
    spr::Act     sprite_act_;
    spr::Palette palette_{};
    bool         palette_override_ = false;
    bool         sprite_active_  = false;
    bool         sprite_has_act_ = false;
    bool         sprite_playing_ = true;
    bool         sprite_sound_   = false;   // View > Play Sprite Sounds
    std::size_t  sprite_action_  = 0;
    std::size_t  sprite_motion_  = 0;
    int          sprite_box_[4]{};          // min_x, min_y, max_x, max_y
    UINT_PTR     sprite_timer_   = 0;

    std::vector<std::uint8_t> audio_data_;

    // Splitter geometry
    int  tree_width_    = 260;
    int  preview_width_ = 320;
    int  dragging_      = 0;   // 0 none, 1 tree splitter, 2 preview splitter
    int  drag_origin_   = 0;
    int  drag_start_size_ = 0;
    int  dpi_           = 96;

    int scaled(int v) const noexcept { return MulDiv(v, dpi_, 96); }
};
