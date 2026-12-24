// Enhancements beyond the original game, each off unless asked for, so the faithful build stays as the original draws and
// plays. (The planned "our code" tree; for now its few switches live here, read by the port where they apply.)

#pragma once

#include <atomic>
#include <cstdint>

namespace port::enhance
{
    // MMPC_WIDESCREEN=1 (16:9) or W:H (21:9, say): how many times wider than 4:3 the city's view opens; 1 when off, and
    // without the native renderer (MMPC_RENDERER), which is what shows the wider picture. The game's camera and its own
    // visibility tests are left as they are (the game logic stays the PS2's): what the wider view adds at the sides is
    // drawn by the extras pass (extras.cpp). The native renderer narrows the world camera's screen and clip matrices by
    // it where they reach VU1 (Span::WorldCamera), so the wider view fits the 640 pixels drawn, and shows those frames
    // that much wider.
    float widescreen();
    // MMPC_VIEW_DISTANCE=<factor> (1.5, 2, 3, up to 4) or max (4): how many times farther than the PS2 the city is drawn;
    // 1 when off or without the native renderer. The extra distance is drawn by the extras pass, and the native renderer
    // moves the fog out by the same factor.
    float viewDistance();
    // Whether the extras pass runs (widescreen or a longer view distance): the city then records its own visible tiles.
    // extrasNow: or only for now, since the mouse looks around (lookMargin).
    bool extrasOn();
    bool extrasNow();
    // MMPC_FRAME_RATE (settings frame_rate): how many pictures a second are shown. The game runs at 59.94 whatever it says; the
    // native renderer draws the pictures between two of its frames, with the camera, the people and the vehicles on their way
    // from one to the other, from what the game sent (its logic is untouched). `auto` by the display, a number (up to 300), or
    // 60 for the game's own frames alone, which is also what no setting means. MMPC_HIGH_REFRESH=1, the older switch, is auto.
    // highRefresh: whether there may be pictures between two frames; pictureRate: how many a second on a display of `hz`
    // (0 when unknown), 0 for one a game frame; `ownRhythm`: the display is known not to follow the pictures (render_display.h).
    // rateByDisplay: `auto`.
    bool highRefresh();
    bool rateByDisplay();
    double pictureRate(double hz, bool ownRhythm = false);
    // The extras pass (extras.cpp) is running: guest code drawn on the side and undone afterwards.
    bool inSidePass();
    void setSidePass(bool on);
    // The city drew its world into the frame list being built (city.cpp): the scene, taken by the extras pass at the
    // list's kick (0 when the city did not draw this frame).
    void noteCityWorld(uint32_t city);
    uint32_t takeCityWorld();
    // The tiles the game's own terrain walk (Terrain_Draw) drew this frame, by tile coordinates (they may lie off the map),
    // so the extras pass draws only the others. Cleared when the walk starts.
    void clearPs2Tiles();
    void notePs2Tile(int col, int row);
    bool isPs2Tile(int col, int row);

    // Mouse look (MMPC_MOUSE_LOOK): in the city the mouse looks around as a PC game's camera does. Sideways turns the player,
    // and so the camera that follows them; up and down swing the camera's eye over the player (its height angle, its
    // distance kept); the wheel steps the zoom level as L1/L2 do. hold (the default): while the right button is held, the
    // cursor hidden and kept in the window; always: whenever the window has the focus; off. MMPC_MOUSE_SENSITIVITY scales
    // it (1 by default), MMPC_MOUSE_INVERT=1 swaps up and down. With the mouse still, the game runs exactly as without it.
    // mouseFrame takes the movement since the last city frame (Player_Update, before the camera's update); the rest read
    // that frame's share.
    void mouseFrame();
    // As the frame list goes out (gfx.cpp DmaList_KickFrame, once a frame, after the frame before ran): the frame's turn and
    // zoom are cleared, and when it did not walk (mouseFrame did not run) the mouse's movement and wheel since are dropped and
    // the pointer let go, so a menu's or a talk's mouse never turns or zooms the player afterwards.
    void mouseEndFrame();
    float mouseTurn();   // radians to add to the player's heading this frame
    float mousePitch();  // radians to add to the camera eye's height angle (kept from frame to frame)
    int mouseZoom();     // zoom steps this frame: below 0 in, above 0 out
    void mouseResetPitch(); // a new zoom level starts at its own angle
    // MMPC_MOUSE_SCRIPT=<file>, for tests: the mouse read from a script instead of the window (headless runs too). Each line
    // `frame dx dy wheel buttons` is one city frame's movement (frames counted by mouseFrame from 0; frames with no line have
    // none); the window counts as focused and nothing is captured. The camera logs the eye's angle while one runs.
    // Two more for tests: MMPC_MOUSE_SPIN=<degrees a second>[:<up and down>], a mouse that goes at that speed by the clock, and
    // MMPC_MOUSE_LATE=<degrees>[:<up and down>], with a script: every picture turned by that much on top of its frame.
    bool mouseScripted();

    // Mouse look at the rate of the pictures (highRefresh). The game takes the mouse 59.94 times a second and what it makes of it is
    // shown two to three frames later. The pictures between its frames are therefore turned, as they are drawn, by what the mouse
    // did since (render_look.h): the city turns about the player, or the eye swings over them, just as the game is about to
    // have it. For that each city frame leaves its camera here, with how far the mouse had gone when the game took it.
    struct Look
    {
        bool known = false;  // the city was on
        bool on = false;     // the mouse looks around
        bool turns = false;  // and the player turned with it this frame (they do not while Circle is held, say)
        bool swings = false; // and the eye goes up and down with it (not at the nearest zoom level)
        float eye[3] = {}, target[3] = {}, player[3] = {};
        float highest = 0.0f, lowest = 0.0f; // the eye's bounds (heights grow downwards: highest is the smaller)
        double yaw = 0.0, pitch = 0.0;       // the mouse's way so far, in radians, as the game has taken it
        double yawStep = 0.0, pitchStep = 0.0; // of it, this frame's
        float marginX = 0.0f, marginY = 0.0f;  // how far beyond the screen's edge the city was drawn for it, in radians
    };
    // The camera of the city frame being made (CityCamera_Update), and at its list's transfer that one with the one of the list
    // before: false when the frame has none. Game thread.
    void noteLook(const Look &camera);
    // The place in the city that the cursor's name and arrow (Span::Label) stand at, and where the game put it on the screen (GS
    // pixels and field lines, 2048 in the middle).
    struct Label
    {
        bool on = false;
        float place[3] = {}, x = 0.0f, y = 0.0f;
    };
    void noteLabel(const Label &label);
    Label takeLabel();
    bool takeLook(Look &before, Look &now);
    // The mouse's way up to this moment, to compare with a Look's (any thread).
    void lookTravel(double &yaw, double &pitch);
    // How much farther to each side, and up and down, this frame's city is drawn (radians): a few degrees while the mouse looks,
    // more the faster it goes, 0 otherwise.
    float lookMarginX();
    float lookMarginY();
    // The bounds of the height angle over the player that the mouse can bring the eye to.
    inline constexpr float kLowestLook = 0.087f, kHighestLook = 1.536f;
    // The height angle that the pitch asked for came to: the mouse has no way to go back over beyond a bound.
    void mousePitchWas(float pitch);

    // Counts the city frames drawn with the wider view (the native renderer shows a frame wide when this moved since the
    // frame before).
    std::atomic<uint64_t> &wideFrames();

    // What the frame list holds from a point on, for the native renderer on a widened frame.
    enum class Span : uint8_t
    {
        Hud = 1,      // the HUD (minimap, phone, markers, windows, text): kept at 4:3 proportions in the middle
        Backdrop = 2, // a HUD piece that covers the 4:3 screen (a menu's frame): the same, its edges out to the wide edges
        WorldCamera = 3, // the world camera's packet: its screen and clip matrices, narrowed as they reach VU1
        Extras = 4,      // the renderer's own mark where the extras pass's batches are spliced in (MMPC_EXTRAS_DEBUG)
        Label = 6,       // the cursor's name and arrow: HUD, but at a place in the city, so they go with it between frames
        Sky = 5,         // the city's sky (2D), up to its world camera: it goes with the camera between frames as well
    };

    // Marks the current end of the frame list (the next DMA tag the game appends) as the start of `span`, until the next
    // mark or the frame's end. Game thread; only while widescreen() is on or the extras pass runs.
    void markFrameList(Span span);

    // The chain walker (game thread, at the list's transfer): the mark at this tag address, taken (0 when none).
    uint8_t takeFrameListMark(uint32_t tagAddress);
    bool frameListMarked();

    // For the pictures between two frames (highRefresh): whose model is being queued, so that they can show each of its parts on its
    // way from where it was in the frame before (render_vif.cpp, betweenInstance). While one of these lives, every instance slot queued
    // (gfx.cpp, queueSlot) is kept as a part of that person, vehicle or ride. Game thread; nothing the game can see.
    enum class Mover : uint32_t
    {
        Person = 1, // people and vehicles, by their index in the map's people
        Player = 2,
        Ride = 3, // a theme park's ride, by its building's index
    };
    class Moving
    {
    public:
        Moving(Mover kind, uint32_t index);
        ~Moving();
        Moving(const Moving &) = delete;
        Moving &operator=(const Moving &) = delete;
    };
    // The slot at `slot` was filled from the matrix at `matrix` (one a model part).
    void noteInstance(uint32_t slot, uint32_t matrix);
    // The chain walker: the part in the slot at this tag address, 0 for none.
    uint32_t instancePart(uint32_t tagAddress);
}
