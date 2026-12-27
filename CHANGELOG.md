# Changelog

All notable changes to SDL++ will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

#### Polygon area fill (`surface_renderer`)
- Added `fill_polygon_area(vertices)`: the area a polygon encloses, its vertices where they
  are, not rounded to pixels; the pixels whose centres lie inside by the even-odd rule, a
  centre on an edge inside where the polygon lies to the right of the edge, or below it on a
  level edge (a GPU's top-left rule), each pixel once and no outline.
  Polygons that share an edge share no pixel, and the corners (-0.5, -0.5) and (3.5, 3.5) fill
  4 x 4 pixels. `fill_polygon()` still rounds the vertices and covers its outline.

#### Line pattern offset
- Added `line_style::offset`: how far into its dash or dot pattern a line starts, in pixels,
  taken modulo the period (negative too; not finite counts as 0). Raising it moves the dashes
  toward the line's start: marching ants. `line_style::dashed()` and `dotted()`, and
  `draw_line_dashed()` / `draw_line_dotted()` on `renderer` and `surface_renderer`, take it as
  a last argument, 0 by default.

#### Pixel modes (`surface_renderer`)
- Added draw state that every draw but `clear()` follows, in this order: `set_alpha_test(bool)`
  skips source pixels that are not fully opaque (the draw colour, or a blended surface's or a
  gradient's own); `set_draw_alpha_mod(uint8_t)` scales the alpha of what remains, as SDL
  modulates a texture's alpha; `set_draw_function(f)` makes each pixel's colour from its place,
  the colour drawn and the colour held, in place of the blend mode, called once per pixel.
  While it runs, the renderer refuses to draw and to change its draw function, index table or
  line style; it may draw on other renderers.
- Added, for indexed surfaces: `set_draw_index(uint8_t)` draws a palette index as it is, and
  `set_draw_index_table()` writes what an `index_table` gives for the index drawn and the index
  a pixel holds, in place of the blend mode; an indexed blended surface is looked up by its own
  indices where the surface drawn on holds them, else by the palette index nearest its colour.
  Where an antialiased edge covers part of a pixel, an index is written if it covers at least
  half.
- Added `video/index_table.hh`: 256 by 256 indices, a value type; the default copies indices
  exactly; `translucent()`, `shade()`, `recolor()` and `from_function()` build one from a
  palette of up to 256 colours.
- `surface_renderer::blend_surface()` follows SDL's blit in two ways: a pixel of the source's
  colour key is left out (a direct key matches the colour bits alone), and an indexed source
  with the palette of the surface drawn on (its colours begin that palette) keeps its indices,
  drawn as `blend_surface_indices()` draws it, in any mode. Before, its pixels went by colour,
  so a colour the palette repeats landed on its first entry.
- Added `surface_renderer::blend_surface_indices()`: an indexed surface drawn onto an indexed
  one by its indices, whatever its palette. Its colour key is left out; the alpha test (by the
  source palette's alpha) and the draw function apply; the rest take the index table's index
  for theirs, or theirs as it is. The blend mode does not apply. An index the surface drawn on
  cannot hold goes by its colour. Direct surfaces are refused.

#### Palette textures (`texture`, `palette`, `renderer`)
- Added `texture::create_indexed(renderer, surface, access)`: an INDEX8 texture of an indexed
  surface's indices that shares the surface's palette, and `create_indexed(renderer, surface,
  palette, access)`, sharing the palette given. Indices of 1, 2 and 4 bits are widened. Refused:
  a surface that is not indexed, a colour key (textures have none: give the entry alpha 0), an
  index past the palette's end, a palette of more than 256 colours.
- Added `texture::create(renderer, format, access, width, height, palette)`: an empty INDEX8
  texture sharing the palette.
- A texture made with a palette is blended if the palette has an entry that is not fully opaque
  at creation, else not.
- Added palette operations, on `palette` and `palette_ref`, each one change of the palette:
  `cycle(first, last, steps)` turns a range round; `copy_from(source, first)` writes another
  palette's colours; `mix(from, to, amount)` makes each entry the mix of two palettes' entries,
  and `mix(from, colour, amount)` of one palette's entries and a colour, rounded to nearest.
- Added `renderer::get_texture_formats()`: the formats a renderer holds textures in itself.
- Added `pixel_format_enum::INDEX2LSB` and `INDEX2MSB`.

#### Typed coordinate spaces
- Added `utility/coordinate_spaces.hh`: coordinates tagged with their space (`display`,
  `window`, `render`, `output`, `texel`, `normalized`, or a library's own) and kind (`pos`,
  `delta`, `extent`, `area`), with an algebra that only compiles meaningful operations
  (`pos - pos = delta`, `pos + delta = pos`; no `pos + pos`, nothing across spaces). Int
  widens to float implicitly within a space; float to int is explicit (`round_to_int`,
  `floor_to_int`, `ceil_to_int`). The float types have SDL_FPoint / SDL_FRect's layout.
- Added typed conversions: `renderer::to_render` / `to_window` for window positions and
  deltas (a delta converts with the scale only), `renderer::to_render` / `to_output` for
  output pixels, `renderer::get_logical_presentation_rect()`; `window::to_window` for
  normalized and display positions, `window::to_display`.
- Added `uv_space` / `uv_pos`: fractions of a texture, the texture coordinates of geometry, with
  `texture::to_uv()` from texels and `texture::to_texel()` back.
- Added `video/vertex.hh`: `sdlpp::vertex` (a `render_pos`, an `fcolor`, a `uv_pos`), laid out
  like SDL_Vertex; `fcolor` is checked to have SDL_FColor's layout.

#### Application Framework
- Added comprehensive SDL3 application model support (`app/*.hh`)
  - `app.hh` - Base application interface and class with automatic window/renderer management
  - `app_impl.hh` - SDL3 callback implementations (SDL_AppInit, SDL_AppIterate, etc.)
  - `app_builder.hh` - Functional-style application builder with method chaining
  - `stateful_app.hh` - Type-safe state management for applications
  - `scene_app.hh` - Scene stack management for menu-driven applications
  - `game_app.hh` - Fixed timestep game loop with interpolation
  - `app_types.hh` - SDL_AppResult wrapper types
- Added convenience macros: `SDLPP_MAIN`, `SDLPP_MAIN_WITH_CONFIG`
- Added support for multiple application paradigms:
  - Class-based with virtual method overrides
  - Function-based with callbacks
  - Builder pattern with lambdas
  - Scene-based with stack management
- Added built-in timing, FPS counter, and delta time calculation
- Added performance monitoring utilities for games

#### I/O and Storage
- Added `iostream.hh` - Comprehensive IOStream wrapper for file and memory I/O
- Added `async_io.hh` - Asynchronous file loading support
- Added `io_common.hh` - Type-safe `file_mode` enum replacing string modes
- Added `storage.hh` - Persistent storage API for user preferences
- All I/O APIs now support `std::filesystem::path`

#### System Information
- Added `cpu.hh` - CPU feature detection and SIMD-aligned memory allocation
- Added `cpu_dispatch.hh` - Runtime CPU feature dispatch utilities
- Added `platform.hh` - Enhanced platform detection with device types
- Added `intrinsics.hh` - Portable CPU intrinsics (memory barriers, prefetch)
- Added platform-specific namespaces: `android`, `ios`, `linux_platform`, `windows`, `x11`

#### Process and Libraries  
- Added `process.hh` - Process creation and inter-process communication
- Added `shared_object.hh` - Dynamic library loading with type-safe symbol lookup

#### Localization
- Added `locale.hh` - Comprehensive locale detection and matching
- Added locale matching algorithms for finding best supported locale
- Added common language and country code constants

#### UI Components
- Added `message_box.hh` - Native message box support with builder pattern
- Added `dialog.hh` - File open/save dialog support
- Added `tray.hh` - System tray icon and menu support

#### Utilities
- Added `guid.hh` - GUID wrapper with C++20 spaceship operator support
- Added `misc.hh` - URL opening and URL utility functions
- Added `string_utils.hh` - String manipulation utilities
- Added `formatters.hh` - Custom formatters for SDL types

### Changed
- **Breaking:** the geometry calls take sdlpp types, not SDL's: `render_geometry` and
  `render_triangle` take a `const texture&` (or no texture, for the vertices' colours) and
  `sdlpp::vertex`; `render_textured_triangle` takes a `const texture&` and three `uv_pos`;
  `make_vertex` returns a `vertex` and takes a `uv_pos`. The `SDL_Texture*` / `SDL_Vertex`
  overloads, and `draw_rect` / `fill_rect` taking an `SDL_FRect`, are removed.
- **Breaking:** `renderer::get_target()`, which returned the bound `SDL_Texture*`, is replaced by
  `has_texture_target()` (is a texture bound?) and `is_target(const texture&)` (is this one?).
- **Breaking:** `namespace sdlpp::window_pos` (the `centered` / `undefined` window
  placement constants) is now `sdlpp::window_placement`; `sdlpp::window_pos` is the
  window-space position type.
- **Breaking:** `texture::create(renderer, format, access, width, height)` refuses indexed
  formats: an indexed texture cannot be drawn without a palette, so it is created with one.
  `texture::create(renderer, surface)` refuses an indexed surface without a palette, of which
  SDL made an INDEX8 texture without one.
- **Breaking:** `texture::set_palette` takes a `palette_ref`, the palette the texture shares,
  and refuses an invalid one; `get_palette()` returns a `palette_ref` (a `const_palette_ref` on
  a const texture), invalid when there is none, as `surface::get_palette()` does.
- **Breaking:** removed `make_palette()` and the second `palette_ptr` from `pixels.hh`;
  `palette::create()` and `palette.hh`'s `palette_ptr` remain.
- Updated all wrappers to use `std::filesystem::path` where appropriate
- Improved error handling consistency across all modules
- Enhanced platform detection with runtime device type checks

### Fixed
- Dashed and dotted lines (`draw_line_dashed`, `draw_line_dotted`, and `draw_line` /
  `draw_line_thick` under a dashed or dotted `line_style`, on `renderer` and
  `surface_renderer`) no longer loop forever on a tiny length: the dashes and dots are counted,
  not summed. A dash plus its gap, or a dot spacing, under one pixel, or a length that is not
  finite, draws the line solid; a dot spacing of zero or less drew one dot before.
- A `palette` passed where a `const_palette_ref` is taken no longer makes GCC's `-Wconversion`
  warn: a const palette converts by a `const_palette_ref` constructor, one that may change
  through its `palette_ref` alone.
- `palette_ref::set_colors` and `palette::set_colors` refuse a first index past the palette's
  end; a large one overflowed the bounds check and wrote out of bounds. An empty run changes
  nothing, where it passed SDL a null pointer and made every texture sharing the palette upload
  it again.
- Fixed SDL3 API compatibility issues (function name changes, parameter updates)
- Fixed process I/O stream lifetime management
- Fixed locale API to work with SDL3's new count parameter
- Fixed various compiler warnings with strict warning flags

## [0.1.0] - Initial Release

### Added
- Core SDL3 wrapper functionality
- Window management
- Rendering system
- Surface operations
- OpenGL context support
- Event handling
- Audio subsystem
- Timer utilities
- Properties system
- Hints system
- Error handling with `tl::expected`
- Comprehensive test suite
- Example applications