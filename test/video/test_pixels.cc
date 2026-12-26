//
// Created by igor on 7/13/25.
//
#include <doctest/doctest.h>
#include <sstream>
#include <utility>
#include <cstring>
#include <vector>

#include "sdlpp/video/pixels.hh"

using namespace sdlpp;

TEST_SUITE("pixels") {

    TEST_CASE("color to_sdl and from_sdl roundtrip") {
        color c(10, 20, 30, 40);
        SDL_Color sdl_c = c.to_sdl();
        color c2 = color::from_sdl(sdl_c);

        CHECK_EQ(c.r, c2.r);
        CHECK_EQ(c.g, c2.g);
        CHECK_EQ(c.b, c2.b);
        CHECK_EQ(c.a, c2.a);
    }

    TEST_CASE("fcolor to_sdl and from_sdl roundtrip") {
        fcolor fc(0.1f, 0.2f, 0.3f, 0.4f);
        SDL_FColor sdl_fc = fc.to_sdl();
        fcolor fc2 = fcolor::from_sdl(sdl_fc);

        CHECK_EQ(fc.r, doctest::Approx(fc2.r));
        CHECK_EQ(fc.g, doctest::Approx(fc2.g));
        CHECK_EQ(fc.b, doctest::Approx(fc2.b));
        CHECK_EQ(fc.a, doctest::Approx(fc2.a));
    }

    TEST_CASE("color <-> fcolor conversions") {
        color c(255, 127, 0, 255);
        fcolor fc(c);  // Use conversion constructor
        color c2(fc);   // Use conversion constructor

        CHECK_EQ(c2.r, c.r);
        CHECK_EQ(c2.g, c.g);
        CHECK_EQ(c2.b, c.b);
        CHECK_EQ(c2.a, c.a);
    }

    TEST_CASE("pixel_format maps and unmaps correctly") {
        pixel_format fmt(pixel_format_enum::RGBA8888);

        color c(255, 128, 64, 255);
        Uint32 pixel = fmt.map_rgba(c);
        color c_back = fmt.get_rgba(pixel);

        CHECK((c_back.r >= 254 && c_back.r <= 255));
        CHECK((c_back.g >= 127 && c_back.g <= 128));
        CHECK((c_back.b >= 63 && c_back.b <= 64));
        CHECK(c_back.a == 255);
    }

    TEST_CASE("RGBA32 stores bytes in R, G, B, A order") {
        pixel_format fmt(pixel_format_enum::RGBA32);

        const Uint32 pixel = fmt.map_rgba(color(10, 20, 30, 40));
        unsigned char bytes[4];
        std::memcpy(bytes, &pixel, sizeof(bytes));

        CHECK(bytes[0] == 10);
        CHECK(bytes[1] == 20);
        CHECK(bytes[2] == 30);
        CHECK(bytes[3] == 40);
    }

    TEST_CASE("pixel_format RAII allocates and frees") {
        pixel_format fmt(pixel_format_enum::RGBA8888);
        CHECK(fmt.details != nullptr);
    }

    TEST_CASE("convert_pixels success returns expected") {
        // Test successful conversion
        int w = 10, h = 10;
        std::vector<char> src_buffer(static_cast<size_t>(w * h * 4), 0);
        std::vector<char> dst_buffer(static_cast<size_t>(w * h * 3));

        auto result = convert_pixels(w, h,
                                     SDL_PIXELFORMAT_RGBA8888, src_buffer.data(), w * 4,
                                     SDL_PIXELFORMAT_RGB24, dst_buffer.data(), w * 3);

        CHECK(result.has_value());
    }

    TEST_CASE("bytes_per_pixel follows SDL_BYTESPERPIXEL") {
        CHECK(bytes_per_pixel(pixel_format_enum::RGBA8888) == 4);
        CHECK(bytes_per_pixel(pixel_format_enum::RGB24) == 3);
        CHECK(bytes_per_pixel(pixel_format_enum::RGB565) == 2);
        CHECK(bytes_per_pixel(pixel_format_enum::INDEX8) == 1);
        CHECK(bytes_per_pixel(pixel_format_enum::INDEX1LSB) == 0);
        static_assert(bytes_per_pixel(pixel_format_enum::ARGB8888) == 4);
    }

    TEST_CASE("the indexed formats are written and read by name") {
        for (const auto& [format, name] : {std::pair{pixel_format_enum::INDEX1LSB, "INDEX1LSB"},
                                           std::pair{pixel_format_enum::INDEX1MSB, "INDEX1MSB"},
                                           std::pair{pixel_format_enum::INDEX2LSB, "INDEX2LSB"},
                                           std::pair{pixel_format_enum::INDEX2MSB, "INDEX2MSB"},
                                           std::pair{pixel_format_enum::INDEX4LSB, "INDEX4LSB"},
                                           std::pair{pixel_format_enum::INDEX4MSB, "INDEX4MSB"},
                                           std::pair{pixel_format_enum::INDEX8, "INDEX8"}}) {
            CAPTURE(name);
            std::ostringstream out;
            out << format;
            CHECK(out.str() == name);
            std::istringstream in(out.str());
            pixel_format_enum read = pixel_format_enum::unknown;
            in >> read;
            CHECK(read == format);
        }
    }

    TEST_CASE("bits_per_pixel follows SDL_BITSPERPIXEL, the small indexed formats included") {
        CHECK(bits_per_pixel(pixel_format_enum::INDEX1LSB) == 1);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX1MSB) == 1);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX2LSB) == 2);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX2MSB) == 2);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX4LSB) == 4);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX4MSB) == 4);
        CHECK(bits_per_pixel(pixel_format_enum::INDEX8) == 8);
        CHECK(bits_per_pixel(pixel_format_enum::RGB565) == 16);
        CHECK(bits_per_pixel(pixel_format_enum::RGB24) == 24);
        CHECK(bits_per_pixel(pixel_format_enum::RGBA8888) == 32);
        CHECK(bits_per_pixel(pixel_format_enum::unknown) == 0);
        // Colour bits, not storage: padded formats take more than they report.
        CHECK(bits_per_pixel(pixel_format_enum::RGB888) == 24);
        CHECK(bytes_per_pixel(pixel_format_enum::RGB888) == 4);
        CHECK(bits_per_pixel(pixel_format_enum::RGB555) == 15);
        CHECK(bytes_per_pixel(pixel_format_enum::RGB555) == 2);
        // FourCC formats are not rows of whole pixels: 0, as SDL reports.
        CHECK(bits_per_pixel(static_cast <pixel_format_enum>(SDL_PIXELFORMAT_YUY2)) == 0);
        CHECK(bits_per_pixel(static_cast <pixel_format_enum>(SDL_PIXELFORMAT_NV12)) == 0);
        static_assert(bits_per_pixel(pixel_format_enum::ARGB8888) == 32);
    }
}
