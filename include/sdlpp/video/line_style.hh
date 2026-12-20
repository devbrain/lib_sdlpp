//
// Created by igor on 2026-06-17.
//

#pragma once

namespace sdlpp {

    /**
     * @brief Type of line styling
     */
    enum class line_style_type {
        solid,
        dashed,
        dotted
    };

    /**
     * @brief Style definition for stateful line drawing
     *
     * Only the lengths of the current type are used. A dash plus its gap, or a dot spacing,
     * under one pixel would cover every pixel anyway, and a length that is not finite has no
     * period: such a style draws its lines solid.
     *
     * @ref offset is how far into its pattern a line starts, in pixels: a dashed line with an
     * offset of 3 starts 3 pixels into its first dash. Raising it moves the dashes or dots
     * toward the line's start, lowering it toward its end: marching ants change it every
     * frame. Any finite value, negative too, taken modulo the pattern's period; one that is not
     * finite counts as 0.
     */
    struct line_style {
        line_style_type type = line_style_type::solid;
        float dash = 8.0f;
        float gap = 8.0f;
        float spacing = 4.0f;
        float offset = 0.0f;

        /**
         * @brief Create a solid line style
         */
        static line_style solid() {
            line_style style;
            style.type = line_style_type::solid;
            return style;
        }

        /**
         * @brief Create a dashed line style
         * @param dash Length of solid dash in pixels
         * @param gap Length of gap in pixels
         * @param offset How far into the pattern the line starts, in pixels
         */
        static line_style dashed(float dash = 8.0f, float gap = 8.0f, float offset = 0.0f) {
            line_style style;
            style.type = line_style_type::dashed;
            style.dash = dash;
            style.gap = gap;
            style.offset = offset;
            return style;
        }

        /**
         * @brief Create a dotted line style
         * @param spacing Space between dots in pixels
         * @param offset How far into the pattern the line starts, in pixels
         */
        static line_style dotted(float spacing = 4.0f, float offset = 0.0f) {
            line_style style;
            style.type = line_style_type::dotted;
            style.spacing = spacing;
            style.offset = offset;
            return style;
        }

        bool operator==(const line_style& other) const = default;
    };
}
