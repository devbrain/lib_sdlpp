//
// Created by igor on 7/13/25.
//

#pragma once

/**
 * @file palette.hh
 * @brief Palette management for SDL3 with proper ownership semantics
 * 
 * This header provides palette wrappers that correctly handle the complex
 * ownership model where palettes can be either owned (created by us) or
 * borrowed (owned by a surface).
 */

#include <sdlpp/core/sdl.hh>
#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/export.hh>
#include <sdlpp/detail/pointer.hh>
#include <sdlpp/video/color.hh>
#include <sdlpp/core/error.hh>
#include <concepts>
#include <cstdint>
#include <string>
#include <type_traits>
#include <span>
#include <memory>
#include <vector>

namespace sdlpp {
    /**
     * @brief Smart pointer type for owned SDL_Palette
     */
    using palette_ptr = pointer <SDL_Palette, SDL_DestroyPalette>;

    class palette;

    /**
     * @brief Non-owning const reference to a palette
     *
     * This class represents a palette that is owned by something else
     * (typically a surface). It provides read-only access to the palette
     * without managing its lifetime.
     */
    class const_palette_ref {
        protected:
            const SDL_Palette* ptr = nullptr;

        public:
            /**
             * @brief Default constructor - creates null reference
             */
            const_palette_ref() = default;

            /**
             * @brief Construct from SDL_Palette pointer
             * @param p SDL_Palette pointer (does not take ownership)
             */
            explicit const_palette_ref(const SDL_Palette* p)
                : ptr(p) {
            }

            /**
             * @brief A read-only view of a const palette.
             *
             * Only a const palette converts here; one that may change converts through its
             * palette_ref, so that a call overloaded for both views picks the mutable one for
             * it, and no conversion competes with that one.
             */
            template <typename P>
                requires (std::is_const_v <P> && std::derived_from <std::remove_const_t <P>, palette>)
            const_palette_ref(P& p); // NOLINT(google-explicit-constructor)

            /**
             * @brief Check if reference is valid
             */
            [[nodiscard]] bool is_valid() const { return ptr != nullptr; }
            [[nodiscard]] explicit operator bool() const { return is_valid(); }

            /**
             * @brief Get the underlying SDL_Palette pointer
             */
            [[nodiscard]] const SDL_Palette* get() const { return ptr; }

            /**
             * @brief Get number of colors in the palette
             */
            [[nodiscard]] size_t size() const {
                return ptr ? static_cast<size_t>(ptr->ncolors) : 0;
            }

            /**
             * @brief Get color at index
             * @param index Color index
             * @return Color at index, or black if index is out of bounds
             */
            [[nodiscard]] color get_color(size_t index) const {
                if (!ptr || index >= static_cast<size_t>(ptr->ncolors)) {
                    return color{0, 0, 0, 255};
                }
                return color::from_sdl(ptr->colors[index]);
            }

            /**
             * @brief Get all colors as a span
             * @return Span of SDL_Color entries
             */
            [[nodiscard]] std::span <const SDL_Color> colors() const {
                if (!ptr || !ptr->colors) return {};
                return {ptr->colors, static_cast <size_t>(ptr->ncolors)};
            }

            /**
             * @brief Copy colors to a vector
             * @return Vector of colors
             */
            [[nodiscard]] std::vector <color> to_vector() const {
                std::vector <color> colors_vec;
                if (ptr && ptr->colors) {
                    colors_vec.reserve(static_cast <size_t>(ptr->ncolors));
                    for (int i = 0; i < ptr->ncolors; ++i) {
                        colors_vec.push_back(color::from_sdl(ptr->colors[i]));
                    }
                }
                return colors_vec;
            }
    };

    /**
     * @brief Non-owning mutable reference to a palette
     *
     * This class represents a palette that is owned by something else
     * but allows modification. Use with caution as the palette lifetime
     * is not managed by this reference.
     */
    class palette_ref : public const_palette_ref {
        public:
            /**
             * @brief Default constructor - creates null reference
             */
            palette_ref() = default;

            /**
             * @brief Construct from SDL_Palette pointer
             * @param p SDL_Palette pointer (does not take ownership)
             */
            explicit palette_ref(SDL_Palette* p)
                : const_palette_ref(p) {
            }

            /**
             * @brief Get the underlying SDL_Palette pointer (mutable)
             */
            [[nodiscard]] SDL_Palette* get() const {
                return const_cast <SDL_Palette*>(ptr);
            }

            /**
             * @brief Set color at index
             * @param index Color index
             * @param c Color to set
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_color(size_t index, const color& c) {
                if (!ptr) {
                    return make_unexpectedf("Invalid palette");
                }
                if (index >= static_cast<size_t>(ptr->ncolors)) {
                    return make_unexpectedf("Index out of bounds");
                }

                SDL_Color colors[1] = {c.to_sdl()};
                if (!SDL_SetPaletteColors(get(), colors, static_cast<int>(index), 1)) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Set multiple colors
             * @param colors Colors to set
             * @param first_index Starting index
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_colors(std::span <const color> colors,
                                                    int first_index = 0) {
                if (!ptr) {
                    return make_unexpectedf("Invalid palette");
                }
                if (first_index < 0 || first_index > ptr->ncolors
                    || colors.size() > static_cast <size_t>(ptr->ncolors - first_index)) {
                    return make_unexpectedf("Index out of bounds");
                }
                if (colors.empty()) {
                    return {};
                }

                // Convert to SDL_Color array
                std::vector <SDL_Color> sdl_colors;
                sdl_colors.reserve(colors.size());
                for (const auto& c : colors) {
                    sdl_colors.push_back(c.to_sdl());
                }

                if (!SDL_SetPaletteColors(get(), sdl_colors.data(),
                                          first_index, static_cast <int>(colors.size()))) {
                    return make_unexpectedf(get_error());
                }

                return {};
            }

            /**
             * @brief Turn entries @p first to @p last round by @p steps, for colour cycling.
             *
             * With @p steps 1 the colour at @p first moves to @p first + 1, and so on, and the
             * colour at @p last wraps round to @p first; a negative @p steps turns the other way.
             * Pixels keep their indices, so what they show moves along the range: water flows,
             * lava glows.
             * @return Error if the palette is invalid, or @p first to @p last is not a range of it
             */
            SDLPP_EXPORT expected <void, std::string> cycle(int first, int last, int steps = 1);

            /**
             * @brief Copy every colour of @p source into this palette, from entry @p first on.
             *
             * @p source may be this palette itself.
             * @return Error if either palette is invalid, or @p source does not fit from @p first
             */
            SDLPP_EXPORT expected <void, std::string> copy_from(const_palette_ref source, int first = 0);

            /**
             * @brief Make each entry the mix of the same entries of @p from and @p to: @p from at
             *        @p amount 0, @p to at 255, and in proportion between.
             *
             * Each channel, alpha included, becomes from + (to - from) * amount / 255, rounded to
             * nearest. This palette's own colours play no part unless it is @p from or @p to, so
             * a fade calls it once a frame with a growing amount, from two palettes that stay as
             * they are: from black to a picture's colours, from day to night.
             * @return Error if a palette is invalid, or the three are not the same size
             */
            SDLPP_EXPORT expected <void, std::string> mix(const_palette_ref from, const_palette_ref to,
                                                          std::uint8_t amount);

            /**
             * @brief Make each entry the mix of the same entry of @p from and the colour @p to, as
             *        the other mix() does: a fade to or from one colour, with no palette of it.
             * @return Error if a palette is invalid, or @p from is not this palette's size
             */
            SDLPP_EXPORT expected <void, std::string> mix(const_palette_ref from, const color& to,
                                                          std::uint8_t amount);
    };

    /**
     * @brief Owning palette wrapper with RAII semantics
     *
     * This class represents a palette that we own and must free.
     * It provides full read/write access to the palette.
     */
    class palette {
        private:
            palette_ptr ptr;

        public:
            /**
             * @brief Default constructor - creates empty palette
             */
            palette() = default;

            /**
             * @brief Construct from existing SDL_Palette pointer
             * @param p SDL_Palette pointer (takes ownership)
             */
            explicit palette(SDL_Palette* p)
                : ptr(p) {
            }

            /**
             * @brief Move constructor
             */
            palette(palette&&) = default;

            /**
             * @brief Move assignment
             */
            palette& operator=(palette&&) = default;

            // Delete copy operations
            palette(const palette&) = delete;
            palette& operator=(const palette&) = delete;

            /**
             * @brief Check if palette is valid
             */
            [[nodiscard]] bool is_valid() const { return ptr != nullptr; }
            [[nodiscard]] explicit operator bool() const { return is_valid(); }

            /**
             * @brief Get the underlying SDL_Palette pointer
             */
            [[nodiscard]] SDL_Palette* get() const { return ptr.get(); }

            /**
             * @brief Get a non-owning mutable reference to this palette
             */
            [[nodiscard]] palette_ref ref() { return palette_ref(ptr.get()); }

            /**
             * @brief Get a non-owning const reference to this palette
             */
            [[nodiscard]] const_palette_ref ref() const { return const_palette_ref(ptr.get()); }

            /**
             * @brief Get a non-owning const reference to this palette
             */
            [[nodiscard]] const_palette_ref cref() const { return const_palette_ref(ptr.get()); }

            /**
             * @brief Implicit conversion to palette_ref for convenience
             */
            [[nodiscard]] operator palette_ref() { return ref(); }

            /**
             * @brief Get number of colors in the palette
             */
            [[nodiscard]] size_t size() const {
                return ptr ? static_cast<size_t>(ptr->ncolors) : 0;
            }

            /**
             * @brief Get color at index
             * @param index Color index
             * @return Color at index, or black if index is out of bounds
             */
            [[nodiscard]] color get_color(size_t index) const {
                if (!ptr || index >= static_cast<size_t>(ptr->ncolors)) {
                    return color{0, 0, 0, 255};
                }
                return color::from_sdl(ptr->colors[index]);
            }

            /**
             * @brief Set color at index
             * @param index Color index
             * @param c Color to set
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_color(size_t index, const color& c) {
                return ref().set_color(index, c);
            }

            /**
             * @brief Set multiple colors
             * @param colors Colors to set
             * @param first_index Starting index
             * @return Expected<void> - empty on success, error message on failure
             */
            expected <void, std::string> set_colors(std::span <const color> colors,
                                                    int first_index = 0) {
                return ref().set_colors(colors, first_index);
            }

            /// @copydoc palette_ref::cycle
            expected <void, std::string> cycle(int first, int last, int steps = 1) {
                return ref().cycle(first, last, steps);
            }

            /// @copydoc palette_ref::copy_from
            expected <void, std::string> copy_from(const_palette_ref source, int first = 0) {
                return ref().copy_from(source, first);
            }

            /// @copydoc palette_ref::mix(const_palette_ref, const_palette_ref, std::uint8_t)
            expected <void, std::string> mix(const_palette_ref from, const_palette_ref to, std::uint8_t amount) {
                return ref().mix(from, to, amount);
            }

            /// @copydoc palette_ref::mix(const_palette_ref, const color&, std::uint8_t)
            expected <void, std::string> mix(const_palette_ref from, const color& to, std::uint8_t amount) {
                return ref().mix(from, to, amount);
            }

            /**
             * @brief Get all colors as a span
             * @return Span of SDL_Color entries
             */
            [[nodiscard]] std::span <const SDL_Color> colors() const {
                if (!ptr || !ptr->colors) return {};
                return {ptr->colors, static_cast <size_t>(ptr->ncolors)};
            }

            /**
             * @brief Copy colors to a vector
             * @return Vector of colors
             */
            [[nodiscard]] std::vector <color> to_vector() const {
                std::vector <color> colors_vec;
                if (ptr && ptr->colors) {
                    colors_vec.reserve(static_cast <size_t>(ptr->ncolors));
                    for (int i = 0; i < ptr->ncolors; ++i) {
                        colors_vec.push_back(color::from_sdl(ptr->colors[i]));
                    }
                }
                return colors_vec;
            }

            /**
             * @brief Create a palette with specified number of colors
             * @param ncolors Number of colors (typically 256 for 8-bit)
             * @return Expected containing palette, or error message
             */
            static expected <palette, std::string> create(int ncolors) {
                SDL_Palette* p = SDL_CreatePalette(ncolors);
                if (!p) {
                    return make_unexpectedf(get_error());
                }
                return palette(p);
            }

            /**
             * @brief Create a standard grayscale palette
             * @param bits Bits per pixel (1-8)
             * @return Expected containing palette, or error message
             */
            static expected <palette, std::string> create_grayscale(int bits = 8) {
                if (bits < 1 || bits > 8) {
                    return make_unexpectedf("Bits must be between 1 and 8");
                }

                int ncolors = 1 << bits;
                auto pal_result = create(ncolors);
                if (!pal_result) {
                    return make_unexpectedf(pal_result.error());
                }

                auto& pal = *pal_result;
                std::vector <color> colors;
                colors.reserve(static_cast <size_t>(ncolors));

                for (int i = 0; i < ncolors; ++i) {
                    uint8_t gray = static_cast <uint8_t>((i * 255) / (ncolors - 1));
                    colors.emplace_back(gray, gray, gray);
                }

                auto set_result = pal.set_colors(colors);
                if (!set_result) {
                    return make_unexpectedf(set_result.error());
                }

                return std::move(pal);
            }

            /**
             * @brief Create a palette with a color ramp
             * @param start Start color
             * @param end End color
             * @param steps Number of steps (must be >= 2)
             * @return Expected containing palette, or error message
             */
            static expected <palette, std::string> create_ramp(const color& start,
                                                               const color& end,
                                                               int steps = 256) {
                if (steps < 2) {
                    return make_unexpectedf("Steps must be at least 2");
                }

                auto pal_result = create(steps);
                if (!pal_result) {
                    return make_unexpectedf(pal_result.error());
                }

                auto& pal = *pal_result;
                std::vector <color> colors;
                colors.reserve(static_cast <size_t>(steps));

                for (int i = 0; i < steps; ++i) {
                    float t = static_cast <float>(i) / static_cast <float>(steps - 1);
                    colors.push_back(lerp(start, end, t));
                }

                auto set_result = pal.set_colors(colors);
                if (!set_result) {
                    return make_unexpectedf(set_result.error());
                }

                return std::move(pal);
            }
    };

    template <typename P>
        requires (std::is_const_v <P> && std::derived_from <std::remove_const_t <P>, palette>)
    const_palette_ref::const_palette_ref(P& p)
        : ptr(p.get()) {
    }
} // namespace sdlpp
