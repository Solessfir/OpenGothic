#pragma once

#include <Tempest/Widget>
#include <Tempest/Texture2d>
#include <Tempest/Timer>

class KeyCodec;

class DocumentMenu : public Tempest::Widget {
  public:
    DocumentMenu(const KeyCodec& key);

    enum Flags : uint8_t {
      F_None,
      F_Margin=1,
      F_Backgr=2,
      F_Font  =4
      };

    struct Page {
      std::string     img;
      std::string     text;
      std::string     font;
      Tempest::Margin margins;
      Flags           flg=F_None;
      };

    // TODO: set default values for these
    struct Show {
      std::vector<Page> pages;
      std::string       font;
      Tempest::Margin   margins;
      std::string       img;
      // map
      bool              showPlayer=false;
      Tempest::Rect     wbounds;
      };

    void show(const Show& doc);
    bool isActive() const { return active; }
    bool hasPageAt(Tempest::Point pos) const;
    void close();
    void tick(uint64_t dt);

    void keyDownEvent(Tempest::KeyEvent &e);
    void keyUpEvent  (Tempest::KeyEvent &e);

  protected:
    void paintEvent(Tempest::PaintEvent& e);

  private:
    struct PageMask {
      int                  w = 0;
      int                  h = 0;
      std::vector<uint8_t> opaque;
      bool                 valid = false;
      bool                 isOpaque(int x, int y) const;
      };

    void                      computeLayout(float& scale, float& k, int& x, int& y) const;

    DocumentMenu::Show        document;
    std::vector<PageMask>     pageMasks;
    const KeyCodec&           keycodec;
    const Tempest::Texture2d* cursor = nullptr;
    bool                      active = false;
  };

