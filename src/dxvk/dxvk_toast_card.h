#pragma once

// Steamgrator: draws the achievement notification on the CPU. No DXVK here, so it can be tested on a PC.
// Fonts are read in small parts, a CJK one takes several MB.

#include <cstdint>
#include <string>
#include <vector>

namespace dxvk::toast {

  struct Card {
    uint32_t width  = 0u;
    uint32_t height = 0u;
    std::vector<uint8_t> rgba;    // sRGB, straight alpha
    bool hasIcon = false;         // the achievement's icon, not the generic one
    uint32_t missingGlyphs = 0u;  // characters no font has
  };

  // Size of the card and its distance from the screen edges, in pixels of a 1080p screen
  constexpr uint32_t CardWidth  = 480u;
  constexpr uint32_t CardHeight = 108u;
  constexpr uint32_t CardMargin = 32u;

  // Pixels per 1080p pixel for an output of this size (0.4 to 2)
  float cardScale(uint32_t outputWidth, uint32_t outputHeight);

  // iconPath: a cached icon ("SGI1", u16 width, u16 height, RGB rows; written by the steamclient's overlay.cpp).
  // Missing or damaged: a generic trophy. False when no font can be read.
  bool renderCard(
    const std::string&              title,
    const std::string&              description,
    const std::string&              iconPath,
    const std::vector<std::string>& fonts,
          float                     scale,
          Card&                     card);

}
