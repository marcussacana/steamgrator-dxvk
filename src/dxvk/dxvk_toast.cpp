#include "dxvk_device.h"
#include "dxvk_toast.h"

namespace dxvk::toast {

  // With less free memory than this nothing is shown, the game needs it more
  constexpr uint64_t MinFreeMemory = 2ull << 20;

  constexpr size_t MaxQueue = 32u;

  constexpr std::chrono::microseconds SlideTime    = std::chrono::milliseconds(350);
  constexpr std::chrono::microseconds TotalTime    = std::chrono::milliseconds(5200);
  constexpr std::chrono::microseconds MaxStep      = std::chrono::milliseconds(100);
  constexpr std::chrono::microseconds OwnerTimeout = std::chrono::seconds(2);
  constexpr std::chrono::microseconds RenderTimeout = std::chrono::seconds(10);


  static std::string overlayFile(const std::string& name) {
    std::string dir = env::getEnvVar("STEAMGRATOR_OVERLAY_DIR");
    return (dir.empty() ? std::string("Z:\\steamgrator\\overlay") : dir) + "\\" + name;
  }


  static uint64_t freeMemory() {
#ifdef _WIN32
    MEMORYSTATUSEX status = { };
    status.dwLength = sizeof(status);

    if (!::GlobalMemoryStatusEx(&status))
      return 0u;

    // STEAMGRATOR_OVERLAY_FREE_MB: tests only
    std::string fake = env::getEnvVar("STEAMGRATOR_OVERLAY_FREE_MB");
    return fake.empty() ? status.ullAvailPhys : uint64_t(std::strtoul(fake.c_str(), nullptr, 10)) << 20;
#else
    return MinFreeMemory;
#endif
  }


  // Opening the file is enough: the port's own mixer plays it, without an audio stream or a thread
  static void playSound() {
#ifdef _WIN32
    HANDLE file = ::CreateFileA(overlayFile("achievement.wav").c_str(), GENERIC_READ,
      FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);

    if (file != INVALID_HANDLE_VALUE)
      ::CloseHandle(file);
#endif
  }


  Overlay& Overlay::get() {
    // Never destroyed: a compiler thread may still use it while the process exits
    static Overlay* s_overlay = new Overlay();
    return *s_overlay;
  }


  void Overlay::push(std::string title, std::string description, std::string icon) {
    std::lock_guard lock(m_mutex);

    if (m_queue.size() >= MaxQueue)
      return;

    m_queue.push_back({ std::move(title), std::move(description), std::move(icon) });
    m_active.store(true, std::memory_order_release);
  }


  Frame Overlay::update(const void* owner, DxvkDevice* device, VkExtent2D output, Card& card) {
    std::lock_guard lock(m_mutex);

    const auto now = clock::now();
    const auto step = std::chrono::duration_cast<std::chrono::microseconds>(now - m_lastFrame);

    if (m_owner != owner) {
      // Another swap chain has it, unless it stopped presenting
      if (m_owner && step < OwnerTimeout)
        return Frame();

      rewind();
      m_owner = owner;
    }

    m_lastFrame = now;

    Frame frame;

    switch (m_state) {
      case State::Idle: {
        if (m_queue.empty()) {
          m_owner = nullptr;
          m_active.store(false, std::memory_order_release);
          break;
        }

        const uint64_t available = freeMemory();

        if (available < MinFreeMemory) {
          Logger::info(str::format("Achievement notification skipped: ", available >> 20, " MB of memory free"));
          m_queue.pop_front();
          break;
        }

        m_state = State::Rendering;
        m_renderStart = now;

        device->runTask([this,
          cGeneration = ++m_generation,
          cItem       = m_queue.front(),
          cScale      = cardScale(output.width, output.height)
        ] {
          render(cGeneration, cItem, cScale);
        });
      } break;

      case State::Rendering:
        if (now - m_renderStart > RenderTimeout)
          next();
        break;

      case State::Ready:
        m_state = State::Showing;
        m_elapsed = std::chrono::microseconds(0);
        card = std::exchange(m_card, Card());
        frame.changed = true;

        m_card.width = card.width;
        m_card.height = card.height;
        [[fallthrough]];

      case State::Showing: {
        // A long frame (loading right after the unlock) must not swallow the notification
        if (!frame.changed) {
          m_elapsed += std::min(step, MaxStep);

          // Not on the first frame: there may be no memory for the texture, see drop
          if (!std::exchange(m_queue.front().sounded, true))
            device->runTask([] { playSound(); });
        }

        if (m_elapsed >= TotalTime) {
          next();
          break;
        }

        const float edge = float(std::min(m_elapsed, TotalTime - m_elapsed).count()) / float(SlideTime.count());
        const float away = 1.0f - std::min(edge, 1.0f);
        const float hidden = away * away * away;

        std::string corner = env::getEnvVar("STEAMGRATOR_OVERLAY_CORNER");
        const bool top = corner == "tl" || corner == "tr";
        const bool left = corner == "tl" || corner == "bl";

        const int32_t margin = int32_t(float(CardMargin) * cardScale(output.width, output.height));
        const int32_t w = int32_t(m_card.width), h = int32_t(m_card.height);
        const int32_t travel = int32_t(float(h + margin) * hidden);

        frame.visible = true;
        frame.rect.offset.x = left ? margin : int32_t(output.width) - w - margin;
        frame.rect.offset.y = top ? margin - travel : int32_t(output.height) - h - margin + travel;
        frame.rect.extent = { m_card.width, m_card.height };
      } break;
    }

    return frame;
  }


  void Overlay::release(const void* owner) {
    std::lock_guard lock(m_mutex);

    if (m_owner == owner) {
      rewind();
      m_owner = nullptr;
    }
  }


  void Overlay::drop(const void* owner) {
    std::lock_guard lock(m_mutex);

    if (m_owner == owner && m_state != State::Idle)
      next();
  }


  bool Overlay::renderItem(const Item& item, float scale, Card& card) {
    std::vector<std::string> fonts;

    for (uint32_t i = 0; i < 5; i++)
      fonts.push_back(overlayFile(str::format("font", i, ".ttf")));

    for (const char* name : { "segoeui.ttf", "arial.ttf", "YuGothM.ttc", "msyh.ttc", "malgun.ttf" })
      fonts.push_back(std::string("C:\\windows\\Fonts\\") + name);

    return renderCard(item.title, item.description, item.icon, fonts, scale, card);
  }


  void Overlay::render(uint32_t generation, const Item& item, float scale) {
    Card card;
    bool ok = false;

    try {
      ok = renderItem(item, scale, card);
    } catch (const std::bad_alloc&) { }

    std::lock_guard lock(m_mutex);

    if (generation != m_generation || m_state != State::Rendering)
      return;

    if (ok) {
      Logger::info(str::format("Achievement notification: ", item.title, card.hasIcon ? "" : " (generic icon)"));
      m_card = std::move(card);
      m_state = State::Ready;
    } else {
      Logger::warn("Achievement notification skipped: no readable font, or out of memory");
      next();
    }
  }


  void Overlay::next() {
    m_generation++;
    m_queue.pop_front();
    m_card = Card();
    m_state = State::Idle;
  }


  // The card's swap chain is gone. Show it again on the next one, unless the player had time to see it
  void Overlay::rewind() {
    if (m_state == State::Idle)
      return;

    if (m_state == State::Showing && m_elapsed > TotalTime / 2) {
      next();
      return;
    }

    m_generation++;
    m_card = Card();
    m_state = State::Idle;
  }

}


extern "C" void __cdecl SteamgratorAchievementUnlocked(const char* title, const char* description, const char* icon) {
  if (!title || !*title)
    return;

  try {
    dxvk::toast::Overlay::get().push(title, description ? description : "", icon ? icon : "");
  } catch (const std::bad_alloc&) { }
}
