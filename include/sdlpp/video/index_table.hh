/**
 * @file index_table.hh
 * @brief What a pixel of an indexed surface becomes when a draw meets it: an index for each
 *        index drawn and each index the pixel holds.
 */
#pragma once

#include <sdlpp/detail/expected.hh>
#include <sdlpp/detail/export.hh>
#include <sdlpp/video/color.hh>
#include <sdlpp/video/palette.hh>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace sdlpp {
    /**
     * @brief For each palette index a draw puts down (the source) and each index a pixel holds
     *        (the destination), the index the pixel then holds: 256 by 256 indices.
     *
     * On an indexed surface colours cannot be mixed; they can only be looked up. A table
     * holds the lookup that a blend would make: translucency, shading what lies underneath,
     * recolouring what is drawn, or anything else made from a function of two colours. The
     * makers build one from a palette, matching each colour made to the nearest palette
     * colour as drawing does; entries can also be set one by one. Where the source or the
     * destination lies past the palette's last colour, a maker leaves the destination.
     *
     * A value type of 64 KB, held on the heap; moving a table copies it, so every table holds
     * all its entries. The default table writes the source index whatever the pixel held:
     * drawn with it, indices are copied exactly. The makers take palettes of up to 256
     * colours.
     */
    class index_table {
        public:
            /// The colour a palette colour becomes, for shade().
            using shade_function = std::function <color(const color& destination)>;
            /// The colour a source colour drawn over a destination colour makes, for from_function().
            using blend_function = std::function <color(const color& source, const color& destination)>;

            /// The table that writes the source index, whatever the pixel held.
            SDLPP_EXPORT index_table();

            index_table(const index_table&) = default;
            index_table& operator=(const index_table&) = default;

            /**
             * @brief The source drawn over the destination at @p alpha, as blend_mode::blend
             *        draws a colour whose alpha is @p alpha times its own.
             *
             * What drawing palette colours in blend_mode::blend with a draw alpha mod of
             * @p alpha stores, as a table: a palette's transparent colours stay transparent.
             */
            [[nodiscard]] SDLPP_EXPORT static expected <index_table, std::string> translucent(
                const_palette_ref palette, std::uint8_t alpha);

            /// The destination's colour changed by @p f, whatever is drawn: shadows, darkening, tints.
            [[nodiscard]] SDLPP_EXPORT static expected <index_table, std::string> shade(
                const_palette_ref palette, const shade_function& f);

            /// The source index changed to @p indices[source], whatever the pixel held: team colours.
            [[nodiscard]] SDLPP_EXPORT static index_table recolor(const std::array <std::uint8_t, 256>& indices);

            /// The colour @p f makes of the source's and the destination's colours.
            [[nodiscard]] SDLPP_EXPORT static expected <index_table, std::string> from_function(
                const_palette_ref palette, const blend_function& f);

            /// The index a pixel holding @p destination holds once @p source is drawn on it.
            [[nodiscard]] std::uint8_t operator()(std::uint8_t source, std::uint8_t destination) const noexcept {
                return entries_[offset(source, destination)];
            }

            /// Make a pixel holding @p destination hold @p index once @p source is drawn on it.
            void set(std::uint8_t source, std::uint8_t destination, std::uint8_t index) noexcept {
                entries_[offset(source, destination)] = index;
            }

            /// What each destination index becomes once @p source is drawn on it.
            [[nodiscard]] std::span <const std::uint8_t, 256> row(std::uint8_t source) const noexcept {
                return std::span <const std::uint8_t, 256>(entries_.data() + offset(source, 0), 256);
            }

            /// The 256 rows one after the other, source 0's first: entry source * 256 + destination.
            [[nodiscard]] const std::uint8_t* data() const noexcept {
                return entries_.data();
            }

            bool operator==(const index_table&) const = default;

        private:
            [[nodiscard]] static std::size_t offset(std::uint8_t source, std::uint8_t destination) noexcept {
                return static_cast <std::size_t>(source) * 256u + destination;
            }

            std::vector <std::uint8_t> entries_;
    };
}
