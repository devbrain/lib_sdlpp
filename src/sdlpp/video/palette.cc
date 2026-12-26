/**
 * @file palette.cc
 * @brief The palette operations: cycling, copying and mixing.
 */

#include <sdlpp/video/palette.hh>

#include <SDL3/SDL.h>

#include <cstddef>
#include <vector>

namespace sdlpp {
    namespace {
        // @p a weighted toward @p b by @p amount out of 255, rounded to nearest: never a half, as 255
        // is odd.
        [[nodiscard]] Uint8 mixed(Uint8 a, Uint8 b, std::uint8_t amount) noexcept {
            const unsigned sum = static_cast <unsigned>(a) * (255u - amount) + static_cast <unsigned>(b) * amount;
            return static_cast <Uint8>((2u * sum + 255u) / 510u);
        }

        [[nodiscard]] SDL_Color mixed(const SDL_Color& a, const SDL_Color& b, std::uint8_t amount) noexcept {
            return SDL_Color{mixed(a.r, b.r, amount), mixed(a.g, b.g, amount), mixed(a.b, b.b, amount),
                             mixed(a.a, b.a, amount)};
        }

        // Writes @p colors into @p palette from entry @p first, in one call to SDL, so that a
        // texture sharing the palette uploads it once.
        [[nodiscard]] expected <void, std::string> write(SDL_Palette* palette, const std::vector <SDL_Color>& colors,
                                                         int first) {
            if (!SDL_SetPaletteColors(palette, colors.data(), first, static_cast <int>(colors.size()))) {
                return make_unexpectedf(get_error());
            }
            return {};
        }

        // Each entry of @p into the mix of the same entry of @p from and the colour @p to(i).
        template <typename To>
        [[nodiscard]] expected <void, std::string> mix_into(SDL_Palette* into, const_palette_ref from, To&& to,
                                                            std::uint8_t amount) {
            const std::span <const SDL_Color> source = from.colors();
            std::vector <SDL_Color> colors;
            colors.reserve(source.size());
            for (std::size_t i = 0; i < source.size(); ++i) {
                colors.push_back(mixed(source[i], to(i), amount));
            }
            return write(into, colors, 0);
        }
    }

    expected <void, std::string> palette_ref::cycle(int first, int last, int steps) {
        if (!ptr) {
            return make_unexpectedf("Invalid palette");
        }
        if (first < 0 || first > last || last >= ptr->ncolors) {
            return make_unexpectedf("Entries", first, "to", last, "are not a range of a palette of", ptr->ncolors,
                                    "colours");
        }
        const int count = last - first + 1;
        int turn = steps % count;
        if (turn < 0) {
            turn += count;
        }
        if (turn == 0) {
            return {};
        }
        std::vector <SDL_Color> colors(static_cast <std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            colors[static_cast <std::size_t>((i + turn) % count)] = ptr->colors[first + i];
        }
        return write(get(), colors, first);
    }

    expected <void, std::string> palette_ref::copy_from(const_palette_ref source, int first) {
        if (!ptr || !source) {
            return make_unexpectedf("Invalid palette");
        }
        const std::span <const SDL_Color> colors = source.colors();
        if (first < 0 || first > ptr->ncolors
            || colors.size() > static_cast <std::size_t>(ptr->ncolors - first)) {
            return make_unexpectedf(colors.size(), "colours from entry", first, "do not fit a palette of",
                                    ptr->ncolors);
        }
        // A copy first: the source may be this palette.
        return write(get(), std::vector <SDL_Color>(colors.begin(), colors.end()), first);
    }

    expected <void, std::string> palette_ref::mix(const_palette_ref from, const_palette_ref to, std::uint8_t amount) {
        if (!ptr || !from || !to) {
            return make_unexpectedf("Invalid palette");
        }
        if (from.size() != size() || to.size() != size()) {
            return make_unexpectedf("Palettes of", from.size(), "and", to.size(), "colours mix into one of", size(),
                                    "only when all three are the same size");
        }
        const std::span <const SDL_Color> target = to.colors();
        return mix_into(get(), from, [&](std::size_t i) { return target[i]; }, amount);
    }

    expected <void, std::string> palette_ref::mix(const_palette_ref from, const color& to, std::uint8_t amount) {
        if (!ptr || !from) {
            return make_unexpectedf("Invalid palette");
        }
        if (from.size() != size()) {
            return make_unexpectedf("A palette of", from.size(), "colours mixes into one of", size(),
                                    "only when both are the same size");
        }
        const SDL_Color target = to.to_sdl();
        return mix_into(get(), from, [&](std::size_t) { return target; }, amount);
    }
}
