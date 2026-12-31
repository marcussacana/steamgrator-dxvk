#include "dxvk_toast_card.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>

namespace dxvk::toast {

  namespace {

    struct Color { float r, g, b; };

    constexpr Color ColorBack   = { 23.0f, 29.0f, 37.0f };
    constexpr Color ColorBorder = { 61.0f, 68.0f, 80.0f };
    constexpr Color ColorTitle  = { 255.0f, 255.0f, 255.0f };
    constexpr Color ColorText   = { 178.0f, 184.0f, 191.0f };
    constexpr Color ColorTrophy = { 255.0f, 200.0f, 60.0f };


    // Signed-area accumulation: every edge adds its coverage, a running sum along the row gives the fill.
    // Overlapping contours of the same direction add up, hence the clamp when the sum is read.
    class Raster {

    public:

      Raster(int w, int h)
      : m_w(w), m_h(h), m_acc(size_t(w + 2) * h) { }

      void line(float ax, float ay, float bx, float by) {
        if (!(std::isfinite(ax) && std::isfinite(ay) && std::isfinite(bx) && std::isfinite(by)) || ay == by)
          return;

        const float dir = ay < by ? 1.0f : -1.0f;

        if (dir < 0.0f) {
          std::swap(ax, bx);
          std::swap(ay, by);
        }

        if (by <= 0.0f || ay >= float(m_h))
          return;

        const float dxdy = (bx - ax) / (by - ay);

        float x = ax;

        if (ay < 0.0f)
          x -= ay * dxdy;

        const int y0 = std::max(0, int(ay));
        const int y1 = std::min(m_h, int(std::ceil(std::min(by, float(m_h)))));

        for (int y = y0; y < y1; y++) {
          float* row = &m_acc[size_t(y) * (m_w + 2)];

          const float dy = std::min(float(y + 1), by) - std::max(float(y), ay);
          const float next = x + dxdy * dy;
          const float d = dy * dir;

          const float xl = std::clamp(std::min(x, next), 0.0f, float(m_w));
          const float xr = std::clamp(std::max(x, next), 0.0f, float(m_w));

          const int il = int(xl);
          const int ir = std::max(int(std::ceil(xr)), il + 1);

          if (ir <= il + 1) {
            const float mid = 0.5f * (xl + xr) - float(il);
            row[il] += d * (1.0f - mid);
            row[il + 1] += d * mid;
          } else {
            const float s = 1.0f / (xr - xl);
            float prev = 0.0f;  // covered part of the edge's area up to the current pixel

            for (int i = il; i <= ir && i < m_w + 2; i++) {
              // Integral of the edge's coverage over [i, i + 1): how much lies right of the edge
              const float u0 = std::clamp((float(i) - xl) * s, 0.0f, 1.0f);
              const float u1 = std::clamp((float(i + 1) - xl) * s, 0.0f, 1.0f);
              const float a = (u1 - u0) / s;
              const float cover = a * 0.5f * (u0 + u1) + (std::max(float(i + 1) - std::max(xr, float(i)), 0.0f));
              row[i] += d * (cover - prev);
              prev = cover;
            }
          }

          x = next;
        }
      }

      void quad(float ax, float ay, float cx, float cy, float bx, float by) {
        const float devx = ax - 2.0f * cx + bx, devy = ay - 2.0f * cy + by;
        const int n = std::clamp(int(std::sqrt(std::sqrt(devx * devx + devy * devy) * 2.0f)) + 1, 1, 16);
        float px = ax, py = ay;

        for (int i = 1; i <= n; i++) {
          const float t = float(i) / float(n), u = 1.0f - t;
          const float qx = u * u * ax + 2.0f * u * t * cx + t * t * bx;
          const float qy = u * u * ay + 2.0f * u * t * cy + t * t * by;
          line(px, py, qx, qy);
          px = qx;
          py = qy;
        }
      }

      template<typename Fn>
      void read(const Fn& fn) const {
        for (int y = 0; y < m_h; y++) {
          float sum = 0.0f;

          for (int x = 0; x < m_w; x++) {
            sum += m_acc[size_t(y) * (m_w + 2) + x];
            const float a = std::min(std::abs(sum), 1.0f);

            if (a > 1.0f / 512.0f)
              fn(x, y, a);
          }
        }
      }

    private:

      int m_w, m_h;
      std::vector<float> m_acc;

    };


    // The parts of a TrueType file the card needs. Reads past the end or of a broken table give zeros.
    class Font {

    public:

      explicit Font(const std::string& path)
      : m_file(std::fopen(path.c_str(), "rb")) {
        if (!m_file)
          return;

        std::setvbuf(m_file, nullptr, _IONBF, 0);  // the window below is the buffer

        uint32_t base = 0u;

        if (u32(0) == 0x74746366u)  // 'ttcf': the first face
          base = u32(12);

        const uint32_t tables = std::min<uint32_t>(u16(base + 4), 64u);
        uint32_t cmap = 0u, head = 0u, hhea = 0u, maxp = 0u;

        for (uint32_t i = 0; i < tables; i++) {
          const uint32_t e = base + 12 + 16 * i, tag = u32(e), offset = u32(e + 8);

          switch (tag) {
            case 0x636d6170u: cmap = offset; break;
            case 0x68656164u: head = offset; break;
            case 0x68686561u: hhea = offset; break;
            case 0x6d617870u: maxp = offset; break;
            case 0x686d7478u: m_hmtx = offset; break;
            case 0x6c6f6361u: m_loca = offset; break;
            case 0x676c7966u: m_glyf = offset; m_glyfSize = u32(e + 12); break;
          }
        }

        if (!cmap || !head || !hhea || !maxp || !m_hmtx || !m_loca || !m_glyf)
          return;  // also fonts with CFF outlines

        m_upem = u16(head + 18);
        m_longLoca = u16(head + 50) != 0;
        m_glyphs = u16(maxp + 4);
        m_metrics = u16(hhea + 34);

        // Unicode subtable: the full range (format 12) over the BMP (format 4)
        const uint32_t subtables = std::min<uint32_t>(u16(cmap + 2), 64u);

        for (uint32_t i = 0; i < subtables; i++) {
          const uint32_t e = cmap + 4 + 8 * i, platform = u16(e), encoding = u16(e + 2);
          const uint32_t offset = cmap + u32(e + 4), format = u16(offset);
          const bool unicode = platform == 0u || (platform == 3u && (encoding == 1u || encoding == 10u));

          if (unicode && (format == 12u || (format == 4u && m_format != 12u))) {
            m_format = format;
            m_cmap = offset;
          }
        }

        m_valid = m_upem >= 16u && m_glyphs && m_metrics && m_format;
      }

      ~Font() {
        if (m_file)
          std::fclose(m_file);
      }

      Font             (const Font&) = delete;
      Font& operator = (const Font&) = delete;

      bool valid() const {
        return m_valid;
      }

      float unit(float size) const {
        return size / float(m_upem);
      }

      uint32_t glyph(uint32_t cp) {
        uint32_t g = m_format == 12u ? glyph12(cp) : glyph4(cp);
        return g < m_glyphs ? g : 0u;
      }

      uint32_t advance(uint32_t g) {
        return u16(m_hmtx + 4 * std::min(g, m_metrics - 1));
      }

      // Bounds in font units; false for a glyph without outline (a space)
      bool bounds(uint32_t g, int16_t (&box)[4]) {
        const uint32_t o = outline(g);

        if (!o)
          return false;

        for (uint32_t i = 0; i < 4; i++)
          box[i] = int16_t(u16(o + 2 + 2 * i));

        return box[2] > box[0] && box[3] > box[1];
      }

      // m: x' = m0 x + m2 y + m4, y' = m1 x + m3 y + m5
      void draw(uint32_t g, const float (&m)[6], Raster& raster, uint32_t depth = 0) {
        const uint32_t o = outline(g);

        if (!o)
          return;

        const int16_t contours = int16_t(u16(o));

        if (contours >= 0)
          drawSimple(o + 10, uint32_t(contours), m, raster);
        else if (depth < 5)
          drawComposite(o + 10, m, raster, depth);
      }

    private:

      FILE*    m_file     = nullptr;
      bool     m_valid    = false;
      bool     m_longLoca = false;
      uint32_t m_cmap = 0u, m_format = 0u, m_hmtx = 0u, m_loca = 0u, m_glyf = 0u, m_glyfSize = 0u;
      uint32_t m_upem = 0u, m_glyphs = 0u, m_metrics = 0u;

      uint8_t  m_window[4096];
      uint32_t m_windowPos  = 0u;
      uint32_t m_windowSize = 0u;

      uint8_t u8(uint32_t p) {
        if (p < m_windowPos || p - m_windowPos >= m_windowSize) {
          m_windowPos = p & ~255u;
          m_windowSize = 0u;

          if (p < 0x7fffff00u && !std::fseek(m_file, long(m_windowPos), SEEK_SET))
            m_windowSize = uint32_t(std::fread(m_window, 1, sizeof(m_window), m_file));

          if (p - m_windowPos >= m_windowSize)
            return 0u;
        }

        return m_window[p - m_windowPos];
      }

      uint32_t u16(uint32_t p) { return uint32_t(u8(p)) << 8 | u8(p + 1); }
      uint32_t u32(uint32_t p) { return u16(p) << 16 | u16(p + 2); }

      uint32_t glyph12(uint32_t cp) {
        uint32_t lo = 0u, hi = u32(m_cmap + 12);

        while (lo < hi) {
          const uint32_t mid = lo + (hi - lo) / 2, e = m_cmap + 16 + 12 * mid;

          if (cp > u32(e + 4))
            lo = mid + 1;
          else if (cp < u32(e))
            hi = mid;
          else
            return u32(e + 8) + (cp - u32(e));
        }

        return 0u;
      }

      uint32_t glyph4(uint32_t cp) {
        if (cp > 0xffffu)
          return 0u;

        const uint32_t segs2 = u16(m_cmap + 6) & ~1u;
        const uint32_t ends = m_cmap + 14, starts = ends + segs2 + 2, deltas = starts + segs2, ranges = deltas + segs2;
        uint32_t lo = 0u, hi = segs2 / 2;

        while (lo < hi) {
          const uint32_t mid = (lo + hi) / 2;

          if (u16(ends + 2 * mid) < cp)
            lo = mid + 1;
          else
            hi = mid;
        }

        if (lo >= segs2 / 2 || u16(starts + 2 * lo) > cp)
          return 0u;

        const uint32_t range = u16(ranges + 2 * lo), delta = u16(deltas + 2 * lo);

        if (!range)
          return (cp + delta) & 0xffffu;

        const uint32_t g = u16(ranges + 2 * lo + range + 2 * (cp - u16(starts + 2 * lo)));
        return g ? (g + delta) & 0xffffu : 0u;
      }

      uint32_t outline(uint32_t g) {
        if (g >= m_glyphs)
          return 0u;

        const uint32_t a = m_longLoca ? u32(m_loca + 4 * g) : 2 * u16(m_loca + 2 * g);
        const uint32_t b = m_longLoca ? u32(m_loca + 4 * g + 4) : 2 * u16(m_loca + 2 * g + 2);
        return a < b && b <= m_glyfSize ? m_glyf + a : 0u;
      }

      struct Point { float x, y; bool on; };

      void drawSimple(uint32_t p, uint32_t contours, const float (&m)[6], Raster& raster) {
        if (!contours || contours > 512u)
          return;

        std::vector<uint32_t> ends(contours);

        for (uint32_t i = 0; i < contours; i++, p += 2) {
          ends[i] = u16(p);

          if (i && ends[i] < ends[i - 1])
            return;
        }

        const uint32_t count = ends.back() + 1;

        if (count > 8192u)
          return;

        p += 2 + u16(p);  // hinting instructions

        std::vector<uint8_t> flags(count);

        for (uint32_t i = 0; i < count; ) {
          const uint8_t f = u8(p++);
          uint32_t repeat = f & 8u ? u8(p++) : 0u;

          for (flags[i++] = f; repeat && i < count; repeat--)
            flags[i++] = f;
        }

        std::vector<Point> points(count);

        for (uint32_t axis = 0; axis < 2; axis++) {
          const uint32_t isShort = axis ? 4u : 2u, same = axis ? 32u : 16u;
          int32_t v = 0;

          for (uint32_t i = 0; i < count; i++) {
            if (flags[i] & isShort)
              v += flags[i] & same ? int32_t(u8(p++)) : -int32_t(u8(p++));
            else if (!(flags[i] & same)) {
              v += int16_t(u16(p));
              p += 2;
            }

            (axis ? points[i].y : points[i].x) = float(v);
          }
        }

        for (uint32_t i = 0; i < count; i++) {
          const float x = points[i].x, y = points[i].y;
          points[i] = { m[0] * x + m[2] * y + m[4], m[1] * x + m[3] * y + m[5], (flags[i] & 1u) != 0u };
        }

        for (uint32_t c = 0, first = 0; c < contours; first = ends[c++] + 1) {
          const uint32_t n = ends[c] + 1 - first;

          if (n >= 2u && ends[c] >= first)
            drawContour(&points[first], n, raster);
        }
      }

      static void drawContour(const Point* pts, uint32_t n, Raster& raster) {
        // Two control points in a row have an implied point between them; start at a real or an implied one
        const auto between = [] (const Point& a, const Point& b) {
          return Point { 0.5f * (a.x + b.x), 0.5f * (a.y + b.y), true };
        };

        const Point start = pts[0].on ? pts[0] : pts[n - 1].on ? pts[n - 1] : between(pts[0], pts[n - 1]);
        Point pen = start, control = { };
        bool curve = false;

        const auto to = [&] (const Point& e) {
          if (curve)
            raster.quad(pen.x, pen.y, control.x, control.y, e.x, e.y);
          else
            raster.line(pen.x, pen.y, e.x, e.y);

          pen = e;
          curve = false;
        };

        for (uint32_t i = pts[0].on ? 1u : 0u; i < n; i++) {
          if (pts[i].on) {
            to(pts[i]);
          } else {
            if (curve)
              to(between(control, pts[i]));

            control = pts[i];
            curve = true;
          }
        }

        to(start);
      }

      void drawComposite(uint32_t p, const float (&m)[6], Raster& raster, uint32_t depth) {
        for (uint32_t i = 0; i < 32u; i++) {
          const uint32_t flags = u16(p), g = u16(p + 2);
          float c[6] = { 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
          p += 4;

          if (flags & 1u) {
            c[4] = float(int16_t(u16(p)));
            c[5] = float(int16_t(u16(p + 2)));
            p += 4;
          } else {
            c[4] = float(int8_t(u8(p)));
            c[5] = float(int8_t(u8(p + 1)));
            p += 2;
          }

          if (!(flags & 2u))  // placed by matching points: not used by text fonts, drawn in place
            c[4] = c[5] = 0.0f;

          const auto f2dot14 = [&] {
            const float v = float(int16_t(u16(p))) / 16384.0f;
            p += 2;
            return v;
          };

          if (flags & 8u) {
            c[0] = c[3] = f2dot14();
          } else if (flags & 0x40u) {
            c[0] = f2dot14();
            c[3] = f2dot14();
          } else if (flags & 0x80u) {
            c[0] = f2dot14();
            c[1] = f2dot14();
            c[2] = f2dot14();
            c[3] = f2dot14();
          }

          const float r[6] = {
            m[0] * c[0] + m[2] * c[1], m[1] * c[0] + m[3] * c[1],
            m[0] * c[2] + m[2] * c[3], m[1] * c[2] + m[3] * c[3],
            m[0] * c[4] + m[2] * c[5] + m[4], m[1] * c[4] + m[3] * c[5] + m[5],
          };

          draw(g, r, raster, depth + 1);

          if (!(flags & 0x20u))
            break;
        }
      }

    };


    class FontSet {

    public:

      explicit FontSet(const std::vector<std::string>& paths)
      : m_paths(paths) { }

      struct Glyph { Font* font = nullptr; uint32_t id = 0u; };

      // The first font that has the character; the next ones are only opened when it is missing
      Glyph find(uint32_t cp) {
        Font* first = nullptr;

        for (size_t i = 0; ; i++) {
          while (i >= m_fonts.size()) {
            if (m_next == m_paths.size())
              return { first, 0u };

            auto font = std::make_unique<Font>(m_paths[m_next++]);

            if (font->valid())
              m_fonts.push_back(std::move(font));
          }

          if (uint32_t g = m_fonts[i]->glyph(cp))
            return { m_fonts[i].get(), g };

          if (!first)
            first = m_fonts[i].get();
        }
      }

    private:

      std::vector<std::string>           m_paths;
      size_t                             m_next = 0u;
      std::vector<std::unique_ptr<Font>> m_fonts;

    };


    std::vector<uint32_t> decodeUtf8(const std::string& s) {
      std::vector<uint32_t> out;

      for (size_t i = 0; i < s.size() && out.size() < 512u; ) {
        const uint8_t c = uint8_t(s[i++]);
        uint32_t cp = c, more = 0u;

        if (c >= 0xf0u) { cp = c & 7u; more = 3u; }
        else if (c >= 0xe0u) { cp = c & 15u; more = 2u; }
        else if (c >= 0xc0u) { cp = c & 31u; more = 1u; }
        else if (c >= 0x80u) continue;

        for (; more && i < s.size() && (uint8_t(s[i]) & 0xc0u) == 0x80u; more--)
          cp = cp << 6 | (uint8_t(s[i++]) & 63u);

        if (more)
          continue;

        out.push_back(cp < 32u || cp == 0xa0u ? 32u : cp);
      }

      return out;
    }


    struct TextGlyph { FontSet::Glyph glyph; uint32_t cp; float advance; };

    bool breaksAnywhere(uint32_t cp) {
      return (cp >= 0x2e80u && cp < 0xa000u) || (cp >= 0xac00u && cp < 0xd7b0u) || (cp >= 0xf900u && cp < 0xfb00u)
          || (cp >= 0xff00u && cp < 0xffa0u) || cp >= 0x20000u;
    }

    using Line = std::vector<TextGlyph>;

    // At most maxLines lines of the width; what does not fit ends in an ellipsis
    std::vector<Line> layoutText(FontSet& fonts, const std::string& text, float size, float width,
                                 size_t maxLines, uint32_t& missing) {
      const auto make = [&] (uint32_t cp) {
        TextGlyph g = { fonts.find(cp), cp, 0.0f };

        if (g.glyph.font)
          g.advance = float(g.glyph.font->advance(g.glyph.id)) * g.glyph.font->unit(size);

        return g;
      };

      const auto widthOf = [] (const Line& l) {
        float w = 0.0f;
        for (const auto& g : l) w += g.advance;
        return w;
      };

      Line all;

      for (uint32_t cp : decodeUtf8(text)) {
        all.push_back(make(cp));
        missing += !all.back().glyph.id;
      }

      std::vector<Line> lines;
      size_t pos = 0u;

      while (lines.size() < maxLines) {
        while (pos < all.size() && all[pos].cp == 32u)
          pos++;

        if (pos == all.size())
          break;

        size_t end = pos, brk = pos;
        float w = 0.0f;

        while (end < all.size() && w + all[end].advance <= width) {
          w += all[end++].advance;

          if (end == all.size() || all[end].cp == 32u || breaksAnywhere(all[end].cp) || breaksAnywhere(all[end - 1].cp))
            brk = end;
        }

        const bool last = lines.size() + 1 == maxLines;

        if (end < all.size() && !last)
          end = brk > pos ? brk : std::max(end, pos + 1);  // a word longer than the line is cut

        Line line(all.begin() + pos, all.begin() + end);

        if (end < all.size() && last) {
          TextGlyph dots = make(0x2026u);

          if (!dots.glyph.id)
            dots = make('.');

          while (!line.empty() && (widthOf(line) + dots.advance > width || line.back().cp == 32u))
            line.pop_back();

          line.push_back(dots);
        }

        lines.push_back(std::move(line));
        pos = end;
      }

      return lines;
    }


    class Canvas {

    public:

      explicit Canvas(Card& card)
      : m_card(card) { }

      void blend(int x, int y, const Color& c, float a) {
        if (x < 0 || y < 0 || x >= int(m_card.width) || y >= int(m_card.height))
          return;

        uint8_t* p = &m_card.rgba[(size_t(y) * m_card.width + x) * 4];
        p[0] = uint8_t(p[0] + (c.r - p[0]) * a + 0.5f);
        p[1] = uint8_t(p[1] + (c.g - p[1]) * a + 0.5f);
        p[2] = uint8_t(p[2] + (c.b - p[2]) * a + 0.5f);
      }

      void text(const Line& line, float size, float x, float baseline, const Color& color) {
        for (const auto& g : line) {
          glyph(g, size, x, baseline, color);
          x += g.advance;
        }
      }

      // Icon area: rounded square with the icon, or the generic trophy
      void icon(float left, float top, float size, const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h) {
        const int x0 = int(left), y0 = int(top), n = int(size);

        if (!rgb.empty()) {
          constexpr int SS = 3;

          for (int y = 0; y < n; y++) {
            for (int x = 0; x < n; x++) {
              Color c = { };

              for (int s = 0; s < SS * SS; s++) {
                const float u = (float(x) + (float(s % SS) + 0.5f) / SS) / float(n) * float(w) - 0.5f;
                const float v = (float(y) + (float(s / SS) + 0.5f) / SS) / float(n) * float(h) - 0.5f;
                sample(rgb, w, h, u, v, c);
              }

              blend(x0 + x, y0 + y, { c.r / (SS * SS), c.g / (SS * SS), c.b / (SS * SS) }, 1.0f);
            }
          }

          return;
        }

        for (int y = 0; y < n; y++)
          for (int x = 0; x < n; x++)
            blend(x0 + x, y0 + y, ColorBorder, 1.0f);

        // A cup: bowl, handles, stem and base, on a 100 x 100 grid
        static const float cup[][2] = { {30,20},{70,20},{68,45},{60,58},{54,62},{54,72},{66,76},{66,82},{34,82},{34,76},{46,72},{46,62},{40,58},{32,45} };
        static const float handle[][2] = { {30,26},{16,26},{18,42},{26,52},{36,55},{33,48},{27,45},{23,33},{31,33} };
        const float s = float(n) / 100.0f;

        const auto poly = [&] (const float (*pts)[2], size_t count, bool mirror) {
          Raster raster(n, n);

          for (size_t i = 0; i < count; i++) {
            const float* a = pts[i];
            const float* b = pts[(i + 1) % count];
            raster.line((mirror ? 100.0f - a[0] : a[0]) * s, a[1] * s, (mirror ? 100.0f - b[0] : b[0]) * s, b[1] * s);
          }

          raster.read([&] (int x, int y, float a) { blend(x0 + x, y0 + y, ColorTrophy, a); });
        };

        poly(cup, std::size(cup), false);
        poly(handle, std::size(handle), false);
        poly(handle, std::size(handle), true);
      }

    private:

      Card& m_card;

      static void sample(const std::vector<uint8_t>& rgb, uint32_t w, uint32_t h, float u, float v, Color& c) {
        u = std::clamp(u, 0.0f, float(w - 1));
        v = std::clamp(v, 0.0f, float(h - 1));
        const uint32_t x0 = uint32_t(u), y0 = uint32_t(v), x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
        const float fx = u - float(x0), fy = v - float(y0);

        const auto add = [&] (uint32_t x, uint32_t y, float a) {
          const uint8_t* p = &rgb[(size_t(y) * w + x) * 3];
          c.r += p[0] * a;
          c.g += p[1] * a;
          c.b += p[2] * a;
        };

        add(x0, y0, (1.0f - fx) * (1.0f - fy));
        add(x1, y0, fx * (1.0f - fy));
        add(x0, y1, (1.0f - fx) * fy);
        add(x1, y1, fx * fy);
      }

      void glyph(const TextGlyph& g, float size, float x, float baseline, const Color& color) {
        int16_t box[4];

        if (!g.glyph.font || g.cp == 32u || !g.glyph.font->bounds(g.glyph.id, box))
          return;

        const float s = g.glyph.font->unit(size);
        const int left = int(std::floor(x + box[0] * s)) - 1, top = int(std::floor(baseline - box[3] * s)) - 1;
        const int w = int(std::ceil((box[2] - box[0]) * s)) + 4, h = int(std::ceil((box[3] - box[1]) * s)) + 4;

        if (w > 512 || h > 512)
          return;

        Raster raster(w, h);
        const float m[6] = { s, 0.0f, 0.0f, -s, x - float(left), baseline - float(top) };
        g.glyph.font->draw(g.glyph.id, m, raster);
        raster.read([&] (int px, int py, float a) { blend(left + px, top + py, color, a); });
      }

    };


    bool loadIcon(const std::string& path, std::vector<uint8_t>& rgb, uint32_t& w, uint32_t& h) {
      FILE* f = path.empty() ? nullptr : std::fopen(path.c_str(), "rb");

      if (!f)
        return false;

      uint8_t header[8];
      bool ok = std::fread(header, 1, sizeof(header), f) == sizeof(header) && !std::memcmp(header, "SGI1", 4);

      if (ok) {
        w = header[4] | header[5] << 8;
        h = header[6] | header[7] << 8;
        ok = w && h && w <= 256u && h <= 256u;
      }

      if (ok) {
        rgb.resize(size_t(w) * h * 3);
        ok = std::fread(rgb.data(), 1, rgb.size(), f) == rgb.size();
      }

      std::fclose(f);

      if (!ok)
        rgb.clear();

      return ok;
    }

  }


  float cardScale(uint32_t outputWidth, uint32_t outputHeight) {
    return std::clamp(std::min(float(outputHeight) / 1080.0f, float(outputWidth) / 1280.0f), 0.4f, 2.0f);
  }


  bool renderCard(
    const std::string&              title,
    const std::string&              description,
    const std::string&              iconPath,
    const std::vector<std::string>& fontPaths,
          float                     s,
          Card&                     card) {
    constexpr float TitleSize = 25.0f, TextSize = 19.0f, TitleHeight = 32.0f, TextHeight = 24.0f, Pad = 16.0f;

    FontSet fonts(fontPaths);

    if (!fonts.find('A').font)
      return false;

    card.width = uint32_t(float(CardWidth) * s + 0.5f);
    card.height = uint32_t(float(CardHeight) * s + 0.5f);
    card.missingGlyphs = 0u;
    card.rgba.resize(size_t(card.width) * card.height * 4);

    // Rounded background with a one pixel border. Transparent corners keep the border's color, so that
    // scaling the texture does not darken the edge.
    const float hw = 0.5f * float(card.width), hh = 0.5f * float(card.height), radius = 8.0f * s, border = std::max(1.0f, s);

    for (uint32_t y = 0; y < card.height; y++) {
      for (uint32_t x = 0; x < card.width; x++) {
        const float qx = std::max(std::abs(float(x) + 0.5f - hw) - hw + radius, 0.0f);
        const float qy = std::max(std::abs(float(y) + 0.5f - hh) - hh + radius, 0.0f);
        const float edge = std::min(hw - std::abs(float(x) + 0.5f - hw), hh - std::abs(float(y) + 0.5f - hh));
        const float dist = qx > 0.0f && qy > 0.0f ? radius - std::sqrt(qx * qx + qy * qy) : edge;
        const float in = std::clamp(dist - border + 0.5f, 0.0f, 1.0f);

        uint8_t* p = &card.rgba[(size_t(y) * card.width + x) * 4];
        p[0] = uint8_t(ColorBorder.r + (ColorBack.r - ColorBorder.r) * in);
        p[1] = uint8_t(ColorBorder.g + (ColorBack.g - ColorBorder.g) * in);
        p[2] = uint8_t(ColorBorder.b + (ColorBack.b - ColorBorder.b) * in);
        p[3] = uint8_t(std::clamp(dist + 0.5f, 0.0f, 1.0f) * 255.0f);
      }
    }

    Canvas canvas(card);

    const float iconSize = float(CardHeight) - 2.0f * Pad;

    { std::vector<uint8_t> rgb;
      uint32_t w = 0u, h = 0u;
      card.hasIcon = loadIcon(iconPath, rgb, w, h);
      canvas.icon(Pad * s, Pad * s, iconSize * s, rgb, w, h);
    }

    const float x = (2.0f * Pad + iconSize) * s;
    const float width = float(card.width) - x - Pad * s;

    const auto head = layoutText(fonts, title, TitleSize * s, width, 1, card.missingGlyphs);
    const auto body = layoutText(fonts, description, TextSize * s, width, 2, card.missingGlyphs);

    float y = 0.5f * (float(CardHeight) - TitleHeight * float(head.size()) - TextHeight * float(body.size()));

    for (const auto& l : head) {
      canvas.text(l, TitleSize * s, x, (y + 0.76f * TitleHeight) * s, ColorTitle);
      y += TitleHeight;
    }

    for (const auto& l : body) {
      canvas.text(l, TextSize * s, x, (y + 0.74f * TextHeight) * s, ColorText);
      y += TextHeight;
    }

    return true;
  }

}
