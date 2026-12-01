// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../demo_renderer.hpp"
#include "../gfn.hpp"
#include "../cloud.hpp"
#include "../catalog_search.hpp"
#include "../stream/stream_settings.hpp"
#include "../input/stream_keyboard.hpp"
#include "stream_draft.hpp"
#include "artwork.hpp"
#include "motion.hpp"

namespace opennow::ui {
// Order is the top navigation order; L1/R1 step through it.
enum class Section { library, recent, browse, settings };
constexpr unsigned recentCapacity=24;
enum class Screen {
    signIn, catalogLoading, catalogEmpty, catalogError, grid, search, detail, settings,
    launching, connecting, cleanupFailed, streamEnded, launchFailed, keyboard
};
enum class SettingsPane { stream, display, controller, cache, account, about, network };
constexpr unsigned gridColumns(Section section) noexcept {return section==Section::library||section==Section::recent?7:10;}
constexpr unsigned settingsPanes=7;

struct HomeTile {
    enum class Stage { hidden, working, done };
    Stage stage=Stage::hidden;
    bool ok=false, cancelling=false;
    unsigned percent=0, revision=0;
    int error=0;
    const char* step="";
    const char* message="";
    char titleId[10]{};
    Game game{};
};

struct Inputs {
    const View& login;
    const CloudView& session;
    const CloudView& library;
    Section section;
    bool streaming, sessionOwned, streamFailed, searchOpen, detailOpen;
    const CloudView* recent=nullptr;
};
Screen screenFor(const Inputs&) noexcept;
const CloudView& catalogFor(Section section,const CloudView& session,const CloudView& library,const CloudView& recent) noexcept;
unsigned settingsRows(SettingsPane pane) noexcept;

unsigned qualifiedPresets(StreamProfile* out, unsigned capacity, bool (*available)(const StreamSettings&)) noexcept;
unsigned storeSiblings(const CloudView& cloud, unsigned index, unsigned* out, unsigned capacity) noexcept;

struct SettingsInfo {
    bool saved=false;
    bool savedUnavailable=false;
    bool loadCorrupt=false;
    bool loadUnreadable=false;
    int saveError=0;
    int cacheSaveError=0;
    unsigned revision=0;
};

struct AudioInfo {
    unsigned capacity=2, requested=0, negotiated=0;
    bool fallback=false;
    bool operator==(const AudioInfo&) const=default;
};

struct Model {
    Screen screen;
    Section section;
    const View& login;
    const CloudView& session;
    const CloudView& library;
    const CloudView& recent;
    const StreamSettings& defaults;
    const StreamSettings& launch;
    const StreamSettings* choices;
    unsigned choiceCount;
    unsigned choice;
    unsigned focus;
    const CatalogSearch& search;
    const char* searchText;
    const char* output;
    bool streaming;
    SettingsPane pane;
    bool settingsContent;
    unsigned settingsRow;
    bool confirmSignOut;
    SettingsInfo settings;
    art::Cache* art;
    unsigned frame;
    const StreamKeyboard& keyboard;
    bool inputReady;
    const StreamSettings& draft;
    StreamCaps caps;
    bool draftAvailable;
    unsigned adjusted;
    const NumberEdit& edit;
    bool editAvailable;
    art::DiskStats disk;
    bool artworkWanted;
    bool confirmClear;
    const StreamSettings& proposal;
    bool confirmFixed;
    AudioInfo audio;
    const char* detailAction;
    const HomeTile& tile;
    Motion* motion=nullptr;
    const NetworkView* network=nullptr;
    bool perfLog=false;
    unsigned endShortcut=0;
    int shortcutRecording=0;
    const char* shortcutNote="";
    const char* streamNote=nullptr;     // shown on the connecting screen while streaming
    bool sessionUnplayable=false;       // the session's profile is beyond this console (failure screen)
    bool videoStats=true;               // Settings > Storage > Video statistics
    bool gpuDraw=true;                  // Settings > Display & audio > Draw the screen with the GPU (next start)
    const char* screenDrawing="";       // what draws the screen in this run, and why
};
void render(ps5::demo::Canvas& canvas, const Model& model) noexcept;
struct Overlay { const StreamKeyboard& keyboard; bool launcher; unsigned speed; bool inputReady; const char* server=""; const char* note=nullptr; };
void renderOverlay(ps5::demo::Canvas& canvas, const Overlay& overlay) noexcept;
// A small notice at the top left of the stream picture.
void renderStreamNote(ps5::demo::Canvas& canvas, const char* text) noexcept;
#ifdef OPENNOW_PS4
// Consoles set to confirm with Circle: Cross and Circle trade places in hints and messages.
void setCircleConfirm(bool circle) noexcept;
#endif
}
