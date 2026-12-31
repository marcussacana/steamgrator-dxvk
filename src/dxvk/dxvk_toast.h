#pragma once

// Steamgrator: achievement notification over the game. The steamclient calls SteamgratorAchievementUnlocked.
// Files are read and the card is drawn on a shader compiler thread, so that the game never waits.
//
// STEAMGRATOR_OVERLAY_CORNER: tl, tr, bl or br (default). STEAMGRATOR_OVERLAY_DIR: folder with font0.ttf to
// font4.ttf and achievement.wav, default Z:\steamgrator\overlay.

#include <atomic>
#include <chrono>
#include <deque>
#include <string>

#include "dxvk_include.h"
#include "dxvk_toast_card.h"

#include "../util/thread.h"
#include "../util/util_time.h"

namespace dxvk {
  class DxvkDevice;
}

namespace dxvk::toast {

  struct Frame {
    bool     visible = false;
    bool     changed = false;  // the card's pixels are in the argument of update(): upload them
    VkRect2D rect    = { };
  };

  class Overlay {
    using clock = dxvk::high_resolution_clock;
  public:

    static Overlay& get();

    void push(std::string title, std::string description, std::string icon);

    // Whether update() has anything to do; read on every present
    bool active() const {
      return m_active.load(std::memory_order_acquire);
    }

    // Advances the notification by one presented frame. owner is the blitter: only one shows the card.
    Frame update(const void* owner, DxvkDevice* device, VkExtent2D output, Card& card);

    void release(const void* owner);

    // The front notification could not be put on screen: not shown at all
    void drop(const void* owner);

  private:

    enum class State { Idle, Rendering, Ready, Showing };

    struct Item {
      std::string title, description, icon;
      bool sounded = false;
    };

    std::atomic<bool> m_active = { false };

    dxvk::mutex       m_mutex;
    std::deque<Item>  m_queue;  // the front is the one in progress
    State             m_state = State::Idle;
    uint32_t          m_generation = 0u;
    const void*       m_owner = nullptr;
    Card              m_card;
    clock::time_point m_lastFrame = { };
    clock::time_point m_renderStart = { };
    std::chrono::microseconds m_elapsed = { };

    bool renderItem(const Item& item, float scale, Card& card);

    void render(uint32_t generation, const Item& item, float scale);

    void next();

    void rewind();

  };

}
