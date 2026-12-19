// Windows: their widget base class, frames, text boxes, menus, the message and name entry windows, the notice line, the
// minimap, the status panel and the city cursor. Widget states: 0 idle, 1 opening, 2 opened, 3 active, 4 closing, 5 closed.

#include "game_functions.h"
#include "game_globals.h"
#include "lifetime.h"
#include "render.h"
#include "sdk.h"

#include <bit>
#include <cmath>
#include <cstddef>

namespace mm
{
    using packet::addressOf;
    using packet::putWords;
    using packet::packTex0;
    using packet::kGsTex0_1;
    using packet::kPsmCt32;

    // ---- the widget base class

    // Widget states: 0 idle, 1 opening, 2 opened, 3 active, 4 closing, 5 closed.
    GuestPtr<Widget> Widget_ctor(GuestPtr<Widget> widget)
    {
        widget->vtable = globals::kWidgetVtable;
        widget->state = widget_state::kIdle;
        widget->timer = 0.0f;
        return widget;
    }

    int Widget_Open(GuestPtr<Widget> widget)
    {
        widget->timer = 0.0f;
        widget->state = widget_state::kOpening;
        return 1; // the original leaves the 1 it stored in v0
    }

    void Widget_Close(GuestPtr<Widget> widget)
    {
        widget->timer = 0.0f;
        widget->state = widget_state::kClosing;
    }

    int Widget_GetState(GuestPtr<Widget> widget) { return widget->state; }

    // Runs the handler for the widget's state (the vtable's onState slots: idle, opening, opened, active,
    // closing, closed) and returns the state after it.
    int Widget_Update(GuestPtr<Widget> widget)
    {
        const uint32_t state = static_cast<uint32_t>(widget->state);
        if (state < 6)
            port::callGuest<void>(widget->vtable->onState[state], widget.address);
        return widget->state;
    }

    void Widget_Idle(GuestPtr<Widget>) {}

    void Widget_Active(GuestPtr<Widget>) {}

    void Widget_Draw(GuestPtr<Widget>, int) {}

    int Widget_IsActive(GuestPtr<Widget> widget) { return widget->state == widget_state::kActive ? 1 : 0; }

    int Widget_IsIdle(GuestPtr<Widget> widget) { return widget->state == widget_state::kIdle ? 1 : 0; }

    // The opening and closing states run on the timer: dt is added, and at 1 the timer starts over and the state
    // moves on (past 5, closed, back to 0, idle). Returns 1 when the state moved.
    int Widget_Step(GuestPtr<Widget> widget, ps2f dt)
    {
        const ps2f timer = widget->timer + dt;
        widget->timer = timer;
        if (timer < ps2f(1.0f))
            return 0;
        widget->timer = 0.0f;
        widget->state = widget->state + 1;
        if (widget->state >= widget_state::kTyping)
            widget->state = widget_state::kIdle;
        return 1;
    }

    namespace
    {
        // The widget step moves the timer by dt and says (1) when the state is over.
        int64_t widgetStep(GuestPtr<Widget> widget, float dt) { return port::callGuest<int64_t>(widget->vtable->step, widget, dt); }
    }

    // The four timed states of a plain widget just run the step by a whole second at once; the result is the step's.
    void Widget_Closed(GuestPtr<Widget> widget) { widgetStep(widget, 1.0f); }

    void Widget_Closing(GuestPtr<Widget> widget) { widgetStep(widget, 1.0f); }

    void Widget_Opened(GuestPtr<Widget> widget) { widgetStep(widget, 1.0f); }

    void Widget_Opening(GuestPtr<Widget> widget) { widgetStep(widget, 1.0f); }

    // The vtable goes back to the base class's before the object is deleted.
    GuestPtr<Widget> Widget_dtor(GuestPtr<Widget> widget, int16_t deleteFlag)
    {
        if (widget)
        {
            widget->vtable = globals::kWidgetVtable;
            if (0 < deleteFlag)
                sdk::operator_delete(widget.address);
        }
        return widget;
    }

    // ---- window frames

    // A window frame: the packet template (0xB0 bytes at 0x1B04B0, its sprite and four words over the fields after it),
    // then the style, place and size, and the corners' depth (their Z).
    GuestPtr<Frame> Frame_ctor(GuestPtr<Frame> frame, int style, int x, int y, int width, int height, uint32_t depth)
    {
        BaseObject_ctor(static_cast<int>(frame.address));
        for (uint32_t i = 0; i < 0xB0u; i += 4)
            port::store<uint32_t>(frame.address + i, port::load<uint32_t>(globals::kFrameTemplate + i));
        Frame_SetStyle(frame, style);
        frame->width = width;
        frame->height = height;
        frame->x = x;
        frame->y = y;
        const auto gsXY = [](int gx, int gy)
        { return (static_cast<uint32_t>(gx + 0x6C0) << 4) | (static_cast<uint32_t>(gy + 0x790) << 20); };
        frame->sprite.xyzA.xy = gsXY(x, y);
        frame->sprite.xyzB.xy = gsXY(x + width, y + height);
        frame->sprite.xyzA.z = depth;
        frame->sprite.xyzB.z = depth;
        return frame;
    }

    namespace
    {
        // Window frame styles pick a cell of the frame texture, in 32nds of its size: three wide, six high, in two
        // rows. Unknown styles keep the previous texture coordinates.
        struct FrameCell
        {
            int style, s0, t0, s1, t1;
        };

        constexpr FrameCell kFrameCells[] = {
            {0, 0, 0, 0, 0},
            {10, 0, 16, 3, 22}, {11, 3, 16, 6, 22}, {12, 6, 16, 9, 22}, {13, 9, 16, 12, 22},
            {20, 0, 22, 3, 28}, {21, 3, 22, 6, 28}, {22, 6, 22, 9, 28}, {23, 9, 22, 12, 28},
            {30, 12, 22, 15, 28}, {31, 12, 22, 15, 28},
            {50, 15, 22, 18, 28}, {51, 18, 22, 21, 28}, {52, 21, 22, 24, 28}, {53, 24, 22, 27, 28},
        };
    }

    void Frame_SetStyle(GuestPtr<Frame> frame, int style)
    {
        frame->style = style;
        for (const FrameCell &cell : kFrameCells)
            if (cell.style == frame->style)
            {
                const auto in32nds = [](int n) { return fromInt(n) / ps2f(32.0f); };
                frame->sprite.stA.s = in32nds(cell.s0);
                frame->sprite.stA.t = in32nds(cell.t0);
                frame->sprite.stB.s = in32nds(cell.s1);
                frame->sprite.stB.t = in32nds(cell.t1);
                return;
            }
    }

    // Window frames: position and size, and the two corners as GS XY words (offset 0x6C0, 0x790; 4 fraction
    // bits horizontally, 16 bits per coordinate).
    void Frame_SetRect(GuestPtr<Frame> frame, int x, int y, int width, int height)
    {
        frame->width = width;
        frame->height = height;
        frame->x = x;
        frame->y = y;
        const auto gsXY = [](int gx, int gy)
        { return (static_cast<uint32_t>(gx + 0x6C0) << 4) | (static_cast<uint32_t>(gy + 0x790) << 20); };
        frame->sprite.xyzA.xy = gsXY(x, y);
        frame->sprite.xyzB.xy = gsXY(x + width, y + height);
    }

    // The frame's corners in GS units, (x0, y0) top left and (x1, y1) bottom right. When either x (or either
    // y) is outside 0..0xFFFF, both become 0.
    void Frame_SetCorners(GuestPtr<Frame> frame, int x0, int y0, int x1, int y1)
    {
        if (x0 < 0 || x1 < 0 || x0 > 0xFFFF || x1 > 0xFFFF)
            x0 = x1 = 0;
        if (y0 < 0 || y1 < 0 || y0 > 0xFFFF || y1 > 0xFFFF)
            y0 = y1 = 0;
        frame->sprite.xyzA.xy = static_cast<uint32_t>(x0) | (static_cast<uint32_t>(y0) << 16);
        frame->sprite.xyzB.xy = static_cast<uint32_t>(x1) | (static_cast<uint32_t>(y1) << 16);
    }

    // The frame's corners in GS units (12.4 fixed point with the screen at 0x6C0, 0x790), as mm_Frame_SetCorners takes
    // them: (x0, y0) the top left, (x1, y1) the bottom right (halfwords each); the y values go through -0x8000 and
    // back, as the original does.
    void Frame_GetRect(GuestPtr<Frame> frame, GuestPtr<uint32_t> x0, GuestPtr<uint32_t> y0, GuestPtr<uint32_t> x1, GuestPtr<uint32_t> y1)
    {
        *x0 = frame->sprite.xyzA.xy & 0xFFFFu;
        *y0 = static_cast<uint32_t>(static_cast<int32_t>(frame->sprite.xyzA.xy) >> 16) & 0xFFFFu;
        *x1 = frame->sprite.xyzB.xy & 0xFFFFu;
        *y1 = static_cast<uint32_t>(static_cast<int32_t>(frame->sprite.xyzB.xy) >> 16) & 0xFFFFu;
        *y0 = *y0 - 0x8000u;
        *y1 = *y1 - 0x8000u;
        *y0 = *y0 + 0x8000u;
        *y1 = *y1 + 0x8000u;
    }

    // A frame is drawn by queueing its sprite packet, which starts the frame (a jump to the one above).
    void Frame_Draw(GuestPtr<Frame> frame) { Dma_AppendCall(static_cast<int>(frame.address)); }

    GuestPtr<Frame> Frame_DeletingDtor(GuestPtr<Frame> frame, int16_t deleteFlag)
    {
        if (frame)
        {
            BaseObject_dtor(static_cast<int>(frame.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(frame.address);
        }
        return frame;
    }

    // ---- text boxes

    void TextBox_SetText(GuestPtr<TextBox> textbox, GuestPtr<char> text, int raw)
    {
        textbox->cursor = 0;
        TextBox_AppendText(textbox, text, raw);
    }

    // Lays `text` out from the cursor on, then blanks the cells after it. `raw` puts it character by
    // character; otherwise it wraps: a word (up to the next delimiter) that would run past the line's end
    // starts the next line, the rest of the line blanked and the character the word starts with (its space)
    // dropped; a word that ends exactly at the line's end drops the character after it; CR and LF end a line.
    void TextBox_AppendText(GuestPtr<TextBox> textbox, GuestPtr<char> text, int raw)
    {
        const auto cellAt = [&](int index) { return textbox->cells + 0x60u * static_cast<uint32_t>(index) + 0x50u; };
        const auto capacity = [&] { return textbox->columns * textbox->rows; };
        const auto blankFrom = [&](int from, int to) {
            uint32_t cell = cellAt(from);
            for (int i = from; i < to; ++i, cell += 0x60u)
                port::store<uint32_t>(cell + 4u, globals::fontData.get());
        };
        uint32_t cell = cellAt(textbox->cursor);
        const auto put = [&](uint8_t c) {
            port::store<uint32_t>(cell + 4u, static_cast<uint32_t>(Font_GetGlyph(c)));
            cell += 0x60u;
            ++textbox->cursor;
        };
        uint32_t p = text.address;
        if (raw != 0)
        {
            while (port::load<int8_t>(p) != 0 && textbox->cursor < capacity())
            {
                const uint8_t c = port::load<uint8_t>(p);
                ++p;
                put(c);
            }
        }
        else
        {
            bool skipNext = false;
            uint32_t wordEnd = p;
            for (; port::load<int8_t>(p) != 0 && textbox->cursor < capacity(); ++p)
            {
                if (p != wordEnd)
                {
                    put(port::load<uint8_t>(p));
                    continue;
                }
                if (skipNext)
                {
                    skipNext = false;
                    ++wordEnd;
                    continue;
                }
                const int8_t c = port::load<int8_t>(p);
                bool lineBreak = true;
                if (c == '\n' || c == '\r')
                    ++wordEnd;
                else
                {
                    wordEnd += static_cast<uint32_t>(sdk::strcspn(p + 1u, globals::kWordDelimiters)) + 1u;
                    const int reach = static_cast<int32_t>(wordEnd + static_cast<uint32_t>(remainder(textbox->cursor, textbox->columns)) - p);
                    lineBreak = textbox->columns < reach;
                    if (!lineBreak && reach == textbox->columns)
                        skipNext = true;
                }
                if (!lineBreak)
                {
                    put(port::load<uint8_t>(p));
                    continue;
                }
                const int start = textbox->cursor;
                const int fill = textbox->columns - remainder(start, textbox->columns);
                int end = start + fill;
                textbox->cursor = start;
                if (end == -1)
                    end = capacity();
                blankFrom(start, end);
                cell += 0x60u * static_cast<uint32_t>(fill);
                textbox->cursor = textbox->cursor + fill;
            }
        }
        const int last = textbox->cursor;
        textbox->cursor = last;
        blankFrom(last, capacity());
    }

    void TextBox_Draw(GuestPtr<TextBox> textbox) { Dma_AppendCall(static_cast<int>(textbox->packet)); }

    namespace
    {
        // A cell position on the GS's 16-bit screen axis: one that is negative or whose far edge leaves it
        // restarts at 0.
        int keepOnAxis(int position, int size)
        {
            const int32_t end = static_cast<int32_t>(static_cast<uint32_t>(position) + static_cast<uint32_t>(size));
            return position < 0 || end >= 0x10000 ? 0 : position;
        }
    }

    // The box's DMA packet. With a palette (`clut`, 16 entries as 8 x 2) an image transfer of it to GS block 0x1E00
    // comes first. Then come the glyph uploads: one transfer per cell of a 32 x 32 4-bit glyph to block 0x1E01 + 2
    // per cell. Each cell's entry is 0x60 bytes, starting at `cells`; the glyph's address goes in at +0x54
    // (mm_TextBox_AppendText). Then the draw: a texture flush, register 8, grey, and a packed GIF tag over the
    // cells (at `sprites`). Each cell is a TEX0 and two (ST, XYZ2) corners of a sprite, row by row at the pitches.
    void TextBox_Build(GuestPtr<TextBox> textbox, int clut)
    {
        GuestPtr<uint32_t> p{textbox->packet};
        const int cells = textbox->columns * textbox->rows;
        if (clut != 0)
            p = packet::emitWords(p, {0x10000006, 0, 0x11000000, 0x50000006,
                              4, 0x10000000, 0xE, 0,
                              0, 0, 0x51, 0,
                              8, 2, 0x52, 0,
                              0, 0x11E00, 0x50, 0,
                              0, 0, 0x53, 0,
                              0x8004, 0x08000000, 0, 0,
                              0x30000004, static_cast<uint32_t>(clut) & 0x7FFFFFFFu, 0, 0x50000004});
        p = packet::emitWords(p, {0x10000002, 0, 0x11000000, 0x50000002,
                          0x8001, 0x10000000, 0xE, 0,
                          0xC, 0x16, 0x52, 0});
        textbox->cells = p.address;
        for (int i = 0; i < cells; ++i)
        {
            packet::emitWords(p, {0x10000004, 0, 0x11000000, 0x50000004,
                          2, 0x10000000, 0xE, 0,
                          0, 0x14011E01u + 2u * static_cast<uint32_t>(i), 0x50, 0,
                          0, 0, 0x53, 0,
                          0x8009, 0x08000000, 0, 0,
                          0x30000009});
            p[22] = 0;
            p[23] = 0x50000009;
            p = p + 24;
        }
        const uint32_t qwc = static_cast<uint32_t>(cells * 5 + 7);
        p = packet::emitWords(p, {qwc | 0x10000000u, 0, 0x11000000, qwc | 0x50000000u,
                          3, 0x10000000, 0xE, 0,
                          0, 0, 0x3F, 0,
                          0x4C00A, 0x54, 8, 0,
                          0x80808080u, 0x3F800000, 1, 0,
                          static_cast<uint32_t>(cells), 0x500B4000, 0x52526, 0});
        textbox->sprites = p.address;

        // TEX0: TBW 1, PSMT4 (0x14), 32 x 32, TCC 1, CLUT at block 0x1E00 loaded (CLD 2); TBP0 per cell.
        constexpr uint64_t kTex0 = (1ull << 14) | (0x14ull << 20) | (5ull << 26) | (5ull << 30) | (1ull << 34) |
                                   (0x1E00ull << 37) | (2ull << 61);
        int y = textbox->y;
        for (int row = 0; row < textbox->rows; ++row, y += textbox->pitchY)
        {
            y = keepOnAxis(y, textbox->charHeight);
            int x = textbox->x;
            for (int column = 0; column < textbox->columns; ++column, x += textbox->pitchX)
            {
                x = keepOnAxis(x, textbox->charWidth);
                const uint32_t block = static_cast<uint32_t>((column + row * textbox->columns) * 2 + 0x1E01) & 0x3FFFu;
                const uint64_t tex0 = kTex0 | block;
                const uint32_t z = static_cast<uint32_t>(textbox->z);
                p = packet::emitWords(p, {static_cast<uint32_t>(tex0), static_cast<uint32_t>(tex0 >> 32), 6, 0,
                                  0, 0, 0, 0,
                                  static_cast<uint32_t>(x), static_cast<uint32_t>(y), z, 0xFF,
                                  0x3EC00000, 0x3F300000, 0, 0,
                                  static_cast<uint32_t>(x) + static_cast<uint32_t>(textbox->charWidth),
                                  static_cast<uint32_t>(y) + static_cast<uint32_t>(textbox->charHeight), z, 0xFF});
            }
        }
        packet::emitWords(p, {0x8001, 0x10000000, 0xE, 0,
                      0, 0, 8, 0,
                      0x60000000, 0, 0, 0});
    }

    // Each layout setter rebuilds the box's packet.
    void TextBox_SetPos(GuestPtr<TextBox> textbox, int x, int y, int z)
    {
        textbox->x = x;
        textbox->y = y;
        textbox->z = z;
        TextBox_Build(textbox, textbox->clut);
    }

    void TextBox_SetPosAndSize(GuestPtr<TextBox> textbox, int x, int y, int charWidth, int charHeight, int pitchX,
                               int pitchY, int z)
    {
        textbox->x = x;
        textbox->y = y;
        textbox->z = z;
        textbox->charWidth = charWidth;
        textbox->charHeight = charHeight;
        textbox->pitchX = pitchX;
        textbox->pitchY = pitchY;
        TextBox_Build(textbox, textbox->clut);
    }

    // Values of 0 or less keep the current setting.
    void TextBox_SetCharSize(GuestPtr<TextBox> textbox, int width, int height, int pitchX, int pitchY)
    {
        if (width > 0)
            textbox->charWidth = width;
        if (height > 0)
            textbox->charHeight = height;
        if (pitchX > 0)
            textbox->pitchX = pitchX;
        if (pitchY > 0)
            textbox->pitchY = pitchY;
        TextBox_Build(textbox, textbox->clut);
    }

    // Sets up a text box of `columns` (twice that many cells wide) by `rows`: its place on screen (0x6C00, 0x7900, depth
    // 16000000), the cell size and pitch (0xC0 by 0xB0), the palette (style -1 and -2 are the two built-in ones at 0x1B24A0 and
    // 0x1B24E0), and the packet buffer (11 quadwords a cell, plus 12 and 8 for a palette) it is then built into; the cells' words
    // at +4 are set to the global at 0x1BDC98.
    GuestPtr<TextBox> TextBox_Init(GuestPtr<TextBox> textbox, int columns, int rows, int style)
    {
        textbox->columns = columns << 1;
        textbox->rows = rows;
        textbox->x = 0x6C00;
        textbox->y = 0x7900;
        textbox->z = 16000000;
        textbox->charWidth = 0xC0;
        textbox->charHeight = 0xB0;
        textbox->pitchX = textbox->charWidth;
        textbox->pitchY = textbox->charHeight;
        textbox->cursor = 0;
        const int32_t cells = textbox->columns * textbox->rows;
        if (style == -1)
            style = static_cast<int>(globals::kTextBoxStyleDefault);
        else if (style == -2)
            style = static_cast<int>(globals::kTextBoxStyleAlternate);
        const int32_t paletteQuads = style != 0 ? 8 : 0;
        textbox->clut = style;
        textbox->packet = sdk::malloc(static_cast<uint32_t>(paletteQuads + 0xC + cells * 11) << 4);
        TextBox_Build(textbox, textbox->clut);
        textbox->cursor = 0;
        const int32_t count = textbox->columns * textbox->rows;
        uint32_t cell = textbox->cells + 0x50u;
        for (int32_t i = 0; i < count; ++i, cell += 0x60u)
            port::store<uint32_t>(cell + 4u, globals::fontData.get());
        return textbox;
    }

    // Waits for the GS (the box's packet may still be in flight), frees the packet and deletes the box when the flag is
    // positive.
    GuestPtr<TextBox> TextBox_dtor(GuestPtr<TextBox> textbox, int16_t deleteFlag)
    {
        if (textbox)
        {
            sdk::sceGsSyncPath(0, 0);
            if (textbox->packet != 0u)
            {
                sdk::free(textbox->packet);
                textbox->packet = 0u;
            }
            if (0 < deleteFlag)
                sdk::operator_delete(textbox.address);
        }
        return textbox;
    }

    // ---- the wait text

    // The "please wait" text box (global at 0x1BDAC4, 20 by 5 characters) with `text`, or the default text (0x1B65F0) when
    // there is none; its frame counters (0x1BDAC8, 0x1BDACC) restart.
    void WaitText_Create(GuestPtr<char> text)
    {
        globals::waitTextBox.set(lifetime::newTextBox(0x14, 5, -1));
        TextBox_SetPos(GuestPtr<TextBox>{globals::waitTextBox.get()}, 0x7380, 0x8080, 0x4A000);
        TextBox_SetCharSize(GuestPtr<TextBox>{globals::waitTextBox.get()}, 0, 0xB0, 0, 0xC0);
        if (text)
            TextBox_SetText(GuestPtr<TextBox>{globals::waitTextBox.get()}, text, 0);
        else
            TextBox_SetText(GuestPtr<TextBox>{globals::waitTextBox.get()}, GuestPtr<char>{globals::kWaitText}, 0);
        globals::waitTextFrames.set(0);
        globals::waitTextMade.set(1);
    }

    // The blinking "please wait" line: its text box (0x1BDAC4), shown flag (0x1BDACC) and frame counter (0x1BDAC8).
    void WaitText_Set(GuestPtr<char> text) { TextBox_SetText(GuestPtr<TextBox>{globals::waitTextBox.get()}, text, 0); }

    void WaitText_Draw()
    {
        if (globals::waitTextMade.get() == 0)
            return;
        if ((static_cast<uint32_t>(globals::waitTextFrames.get()) & 0x30u) != 0)
            TextBox_Draw(GuestPtr<TextBox>{globals::waitTextBox.get()});
        globals::waitTextFrames.set(globals::waitTextFrames.get() + 1);
    }

    // Both forward to the text box; the result is whatever v0 the text box call left.
    int WaitText_Append(GuestPtr<char> text)
    {
        TextBox_AppendText(GuestPtr<TextBox>{globals::waitTextBox.get()}, text, 0);
        return port::guestV0();
    }

    // The "please wait" text box (global at 0x1BDAC4).
    void WaitText_Delete()
    {
        lifetime::deleteTextBox(globals::waitTextBox.address);
    }

    // ---- the message window: a 0x200-byte text being typed (source), the shown lines (lines, four of 0x24)

    // The message window: a text box of 18 by 4 (style -2) in the window, a frame for the "more" arrow (arrowPacket), and the shared
    // building model (0x1F3B2C, model).
    GuestPtr<MsgWin> MsgWin_ctor(GuestPtr<MsgWin> msgwin)
    {
        Widget_ctor(GuestPtr<Widget>{msgwin.address});
        msgwin->base.vtable = globals::kMsgWinVtable;
        msgwin->text = GuestPtr<TextBox>{lifetime::newTextBox(0x12, 4, -2)};
        TextBox_SetPos(msgwin->text, 0x7240, 0x8240, -0x100000);
        const uint32_t memory = sdk::operator_new(0xC0u);
        uint32_t arrow = 0u;
        if (memory != 0u)
            arrow = Frame_ctor(GuestPtr<Frame>{memory}, 0x14, 0x21C, 0xBA, 0x18, 0xC, 0x10000000u).address;
        msgwin->arrowPacket = arrow;
        msgwin->model = globals::talkSceneModel.get();
        return msgwin;
    }

    // Message windows draw in pass 2: the window node, scaled in x by the open (state 1) or close (state 4)
    // timer, then while shown the text and, in state 3, the "more" arrow blinking every 16 frames (a frame
    // counter at 0x1BDA00, set up on first use like a static local, flag 0x1BDA04).
    // The message window's update (vtable slot 0x14). While typing (state 6), Cross skips the typing delay and
    // the next character goes out; the result is then whatever the caller had in s0, which the original hands
    // back without setting v0 (its caller compares it with 7). Otherwise the widget update and its state.
    int MsgWin_Update(GuestPtr<MsgWin> msgwin)
    {
        const int callerS0 = port::guestS0();
        if (msgwin->base.state == widget_state::kTyping)
        {
            if ((Pad_Pressed(0) & pad::kCross) != 0)
                msgwin->typeDelay = 0;
            MsgWin_TypeNext(msgwin);
            return callerS0;
        }
        return Widget_Update(GuestPtr<Widget>::of(msgwin->base));
    }

    void MsgWin_Draw(GuestPtr<MsgWin> msgwin, int pass)
    {
        if (pass != 2 || msgwin->base.state == widget_state::kIdle)
            return;
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(msgwin->model, msgwin->node));
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix}); // identity
        matrix[3].y = 0.01f;
        matrix[3].z = -4.4f;
        if (msgwin->base.state == widget_state::kOpening)
            matrix[0].x = msgwin->base.timer;
        else if (msgwin->base.state == widget_state::kClosing)
            matrix[0].x = ps2f(1.0f) - msgwin->base.timer;
        A3DObject_DrawNode(msgwin->model, msgwin->node);
        const int state = msgwin->base.state;
        if (state == widget_state::kIdle || state == widget_state::kOpening || state == widget_state::kOpened || state == widget_state::kClosing ||
            state == widget_state::kClosed)
            return;
        if (globals::msgWinBlinkStarted.get() == 0)
        {
            globals::msgWinBlinkFrames.set(0);
            globals::msgWinBlinkStarted.set(1);
        }
        globals::msgWinBlinkFrames.set(globals::msgWinBlinkFrames.get() + 1);
        if (msgwin->base.state == widget_state::kActive && ((globals::msgWinBlinkFrames.get() >> 4) & 1) == 0)
            Dma_AppendCall(static_cast<int>(msgwin->arrowPacket));
        TextBox_Draw(msgwin->text);
    }

    // Starts the next text (in state 3): copied in, typing from its start up to the first delimiter (0x1B5A78);
    // with four lines shown the oldest scrolls away. Returns 1, or 0 in other states.
    int MsgWin_NextLine(GuestPtr<MsgWin> msgwin, GuestPtr<char> text)
    {
        if (msgwin->base.state != widget_state::kActive)
            return 0;
        sdk::strcpy(port::guest(msgwin->source), text.address);
        msgwin->base.state = widget_state::kTyping;
        msgwin->readAt = GuestPtr<char>{port::guest(msgwin->source)};
        const int length = sdk::strcspn(msgwin->readAt.address, globals::kMsgWinWordBreaks);
        msgwin->wordEnd = GuestPtr<char>{msgwin->readAt.address + static_cast<uint32_t>(length)};
        if (static_cast<int32_t>(msgwin->writeAt.address - port::guest(msgwin->lines)) / 36 >= 4)
        {
            sdk::memmove(port::guest(msgwin->lines), port::guest(msgwin->lines) + 0x24u, 0x6D);
            TextBox_SetText(msgwin->text, GuestPtr<char>{port::guest(msgwin->lines)}, 1);
            msgwin->writeAt = GuestPtr<char>{msgwin->writeAt.address - 0x24u};
        }
        msgwin->typeDelay = 4;
        return 1;
    }

    // Opens the window for model node `node` with sound `sound`: nothing typed or shown yet, the waiting text
    // (0x1B5A80) in the text box. Returns 1.
    int MsgWin_SetMessage(GuestPtr<MsgWin> msgwin, int node, uint8_t sound)
    {
        const uint32_t w = msgwin.address;
        Widget_Open(GuestPtr<Widget>{w});
        msgwin->node = node;
        msgwin->sound = sound;
        msgwin->bracketed = 0;
        msgwin->typeDelay = 0;
        msgwin->source[0] = static_cast<char>(0);
        msgwin->lines[0] = static_cast<char>(0);
        msgwin->readAt = GuestPtr<char>{port::guest(msgwin->source)};
        msgwin->wordEnd = GuestPtr<char>{msgwin->readAt.address};
        msgwin->writeAt = GuestPtr<char>{port::guest(msgwin->lines)};
        msgwin->exactFit = 0;
        TextBox_SetText(msgwin->text, GuestPtr<char>{globals::kMsgWinEmptyText}, 1);
        return 1;
    }

    // Types the next character of the message into the lines (36 columns, 4 lines): every `typeDelay` frames (a counter
    // at 0x1BDA08) a character moves from the text (read at readAt) to the line buffer (lines, written at writeAt). A
    // message outside brackets (the bracket glyph pairs at 0x1B5A70 and 0x1B5A72) plays its sound for the character.
    // At the end of a word (up to the next delimiter, 0x1B5A78) that does not fit the line, the rest of the line is
    // padded with spaces first (exactFit marks a word that exactly fills it); a line break pads the same. At the end of
    // the text the state becomes 3 and the last line is padded. With four lines full, the oldest scrolls away.
    void MsgWin_TypeNext(GuestPtr<MsgWin> msgwin)
    {
        uint32_t cursor = msgwin->readAt.address;
        const auto typeAt = [](uint32_t at) { return port::load<int8_t>(at); };
        if (typeAt(cursor) != 0)
        {
            if (msgwin->bracketed == 0)
            {
                if (typeAt(cursor) == typeAt(globals::kMsgWinOpenAngle) || typeAt(cursor) == typeAt(globals::kMsgWinOpenParen))
                    msgwin->bracketed = 1;
            }
            else if (typeAt(cursor) == typeAt(globals::kMsgWinCloseAngle) || typeAt(cursor) == typeAt(globals::kMsgWinCloseParen))
                msgwin->bracketed = 0;
            if (msgwin->bracketed == 0)
                Se_PlayMessageSound(static_cast<char>(static_cast<int8_t>(msgwin->sound)));
        }
        if (globals::msgWinTypeStarted.get() == 0)
        {
            globals::msgWinTypeFrames.set(0);
            globals::msgWinTypeStarted.set(1);
        }
        globals::msgWinTypeFrames.set(globals::msgWinTypeFrames.get() + 1);
        if (msgwin->typeDelay > globals::msgWinTypeFrames.get())
            return;
        globals::msgWinTypeFrames.set(0);
        cursor = msgwin->readAt.address;
        const uint32_t text = msgwin->writeAt.address;
        const uint32_t lines = port::guest(msgwin->lines);
        bool newLine = false;
        if (cursor < msgwin->wordEnd.address)
        {
            msgwin->writeAt = GuestPtr<char>{text + 1u};
            port::store<int8_t>(text, typeAt(cursor));
        }
        else if (typeAt(cursor) == 0)
        {
            msgwin->bracketed = 0;
            msgwin->base.state = widget_state::kActive;
            const int32_t column = static_cast<int32_t>(msgwin->writeAt.address - lines) % 0x24;
            if (column != 0)
            {
                const int32_t pad = 0x24 - column;
                sdk::memset(msgwin->writeAt.address, 0x20, pad);
                msgwin->writeAt = GuestPtr<char>{msgwin->writeAt.address + static_cast<uint32_t>(pad)};
            }
            msgwin->exactFit = 0;
        }
        else
        {
            int word = sdk::strcspn(cursor + 1u, globals::kMsgWinWordBreaks) + 1;
            if (word > 0x23)
                word = 0x23;
            if (msgwin->exactFit == 0)
            {
                const uint32_t at = msgwin->writeAt.address;
                const int8_t c = typeAt(msgwin->readAt.address);
                const int32_t room = 0x24 - static_cast<int32_t>(at - lines) % 0x24;
                if (c == '\n' || c == '\r' || room - word < 0)
                {
                    sdk::memset(at, 0x20, room);
                    newLine = true;
                    msgwin->writeAt = GuestPtr<char>{msgwin->writeAt.address + static_cast<uint32_t>(room)};
                }
                else if (room == word)
                {
                    msgwin->exactFit = 1;
                    const uint32_t write = msgwin->writeAt.address;
                    const int8_t next = typeAt(msgwin->readAt.address);
                    msgwin->writeAt = GuestPtr<char>{write + 1u};
                    port::store<int8_t>(write, next);
                }
                else
                {
                    msgwin->writeAt = GuestPtr<char>{at + 1u};
                    port::store<int8_t>(at, c);
                }
            }
            else
            {
                msgwin->exactFit = 0;
                newLine = true;
            }
            msgwin->wordEnd = GuestPtr<char>{msgwin->wordEnd.address + static_cast<uint32_t>(word)};
        }
        msgwin->readAt = GuestPtr<char>{msgwin->readAt.address + 1u};
        port::store<int8_t>(msgwin->writeAt.address, 0);
        if (newLine && static_cast<int32_t>(msgwin->writeAt.address - lines) / 0x24 > 3 && typeAt(msgwin->readAt.address) != 0)
        {
            sdk::memmove(lines, port::guest(msgwin->lines) + 0x24u, 0x6D);
            TextBox_SetText(msgwin->text, GuestPtr<char>{lines}, 1);
            msgwin->writeAt = GuestPtr<char>{msgwin->writeAt.address - 0x24u};
        }
        else
            TextBox_AppendText(msgwin->text, GuestPtr<char>{text}, 1);
    }

    // The windows fade in and out by a tenth a frame: when the step ends they are open (state 3) or gone (0).
    void MsgWin_Closing(GuestPtr<MsgWin> msgwin)
    {
        if (widgetStep(GuestPtr<Widget>::of(msgwin->base), 0.1f) != 0)
            msgwin->base.state = widget_state::kIdle;
    }

    void MsgWin_Opening(GuestPtr<MsgWin> msgwin)
    {
        if (widgetStep(GuestPtr<Widget>::of(msgwin->base), 0.1f) != 0)
            msgwin->base.state = widget_state::kActive;
    }

    GuestPtr<MsgWin> MsgWin_dtor(GuestPtr<MsgWin> msgwin, int16_t deleteFlag)
    {
        if (msgwin)
        {
            msgwin->base.vtable = globals::kMsgWinVtable;
            lifetime::deleteFrame(msgwin.field(&MsgWin::arrowPacket).address);
            lifetime::deleteTextBox(msgwin.field(&MsgWin::text).address);
            Widget_dtor(GuestPtr<Widget>{msgwin.address}, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(msgwin.address);
        }
        return msgwin;
    }

    // ---- list menus

    // Builds a list menu: `visible` rows of `rowHeight` in a box reaching `width` right of x, a cursor frame, 32 empty
    // items (3 words each from +0xE4) and the clipping mask the menu draws first (ListMenuMask: its corners all 0 until
    // placed), then places the list at x, y with its texts' depth (mm_ListMenu_Place).
    GuestPtr<ListMenu> ListMenu_ctor(GuestPtr<ListMenu> menu, int visible, int rowHeight, int width, int x, int y, int depth)
    {
        const uint32_t m = menu.address;
        menu->visibleItems = visible;
        menu->itemHeight = rowHeight;
        menu->width = width;
        menu->cursorY = 0;
        menu->scroll = 0;
        menu->boxedItems = 0;
        menu->nextItem = 0;
        menu->itemCount = 0;
        menu->canCancel = 1;
        menu->canSelect = 1;
        menu->scrollStep = 0;
        const uint32_t memory = sdk::operator_new(0xC0u);
        uint32_t frame = 0u;
        if (memory != 0u)
            frame = Frame_ctor(GuestPtr<Frame>{memory}, 0x1E, 0, 0, 0x18, 0xC, 0x10000000u).address;
        menu->cursorFrame = GuestPtr<Frame>{frame};
        for (uint32_t offset = 0xE4u; offset < 0xE4u + 32u * 0xCu; offset += 4u)
            port::store<uint32_t>(m + offset, 0u);
        ListMenuMask &mask = menu->mask;
        packet::putWords(mask.dmaTag, {packet::kCnt | 0xCu, 0u});
        packet::putWords(mask.vifCodes, {0x11000000u, 0x5000000Cu});           // FLUSH, DIRECT 12
        packet::putWords(mask.gifTag, {0x800Bu, 0x10000000u, 0xEu, 0u});       // 11 loops (EOP) of A+D
        packet::putAd(mask.maskTest, 0x32001u, 0u, packet::kGsTest1);
        packet::putAd(mask.prim, 6u, 0u, packet::kGsPrim);
        for (GsAdWrite &corner : mask.corners)
            packet::putAd(corner, 0u, 0xFFFFFFFFu, packet::kGsXyzf2);          // Z 0xFFFFFF, the greatest
        packet::putAd(mask.drawTest, 0x5000Fu, 0u, packet::kGsTest1);
        packet::putWords(mask.ret, {packet::kRet, 0u, 0u, 0u});
        ListMenu_Place(menu, x, y, depth);
        return menu;
    }

    // Scrolls so `item` is visible: the cursor moves down the first page, after that the list scrolls under it.
    void ListMenu_ScrollTo(GuestPtr<ListMenu> menu, int item)
    {
        if (item < menu->visibleItems)
        {
            menu->scroll = 0;
            menu->cursorY = item * menu->itemHeight;
        }
        else
        {
            menu->scroll = menu->itemHeight * (menu->visibleItems - (item + 1));
            menu->cursorY = menu->itemHeight * (menu->visibleItems - 1);
        }
    }

    // Places the list's box at x, y (screen pixels) with its texts' depth, and the clipping mask's four sprites around
    // the box (ListMenuMask), to the screen's edges. The box runs from 0x20 left of x (the cursor frame's column) to
    // width right of it, and from a third of a row above the first row to a third of a row below the last. Corners
    // are GS 12.4 fixed point with the screen (640 by 224) at 0x6C0, 0x790.
    void ListMenu_Place(GuestPtr<ListMenu> menu, int x, int y, int depth)
    {
        menu->x = x;
        menu->y = y;
        menu->depth = depth;
        const int third = menu->itemHeight / 3;
        const uint32_t left = static_cast<uint32_t>(menu->x + 0x6A0) << 4;
        const uint32_t right = static_cast<uint32_t>(menu->x + menu->width + 0x6C0) << 4;
        const auto gsY = [](int row) { return static_cast<uint32_t>(row + 0x790) << 20; };
        GsAdWrite *corner = menu->mask.corners;
        corner[0].value[0] = 0x79006C00u;                // left of the box: the screen's top left
        corner[1].value[0] = left | 0x87000000u;         // to the box's left at the bottom
        corner[2].value[0] = left | 0x79000000u;         // above: the box's left at the top
        corner[3].value[0] = gsY(menu->y - third) | right;       // to the box's top right
        corner[4].value[0] = gsY(menu->y + menu->visibleItems * menu->itemHeight + third) | left; // below
        corner[5].value[0] = right | 0x87000000u;
        corner[6].value[0] = right | 0x79000000u;        // right of the box: its right at the top
        corner[7].value[0] = 0x87009400u;                // to the screen's bottom right
    }

    namespace
    {
        // List items: a text box each. Item numbers are checked against 32 only (the list holds 31), so they are
        // looked up as guest addresses like the original.
        GuestPtr<ListMenuItem> listItem(GuestPtr<ListMenu> menu, int item)
        {
            return GuestPtr<ListMenuItem>::of(menu->items[0]) + item;
        }
    }

    // Sets the text of `item` (-1: the next unfilled one); filling the next item advances the fill position
    // and grows the item count.
    void ListMenu_SetItemText(GuestPtr<ListMenu> menu, GuestPtr<char> text, int item)
    {
        if (item == -1)
            item = menu->nextItem;
        if (item >= 0x20 || !listItem(menu, item)->text)
            return;
        TextBox_SetText(listItem(menu, item)->text, text, 0);
        if (item == menu->nextItem)
            ++menu->nextItem;
        if (menu->itemCount < menu->nextItem)
            menu->itemCount = menu->nextItem;
    }

    // The menu: its clipping mask first (ListMenuMask), then the item texts centred in their rows (one row beyond each
    // end of the box too, for the mask to cut while the list scrolls), then the cursor frame beside the cursor row; Z
    // is cleared afterwards, which takes the mask away again.
    void ListMenu_Draw(GuestPtr<ListMenu> menu)
    {
        if (menu->itemCount == 0)
            return;
        Dma_AppendCall(static_cast<int>(menu.address));
        int y = menu->scroll + menu->y;
        for (int i = 0; i < menu->itemCount; ++i, y += menu->itemHeight)
        {
            const int height = menu->itemHeight;
            const bool visible = menu->y - height <= y && y <= menu->y + height * (menu->visibleItems + 1);
            if (!visible || !listItem(menu, i)->text)
                continue;
            const int centre = (height - listItem(menu, i)->textHeight) / 2;
            TextBox_SetPos(listItem(menu, i)->text, (menu->x + 0x6C0) << 4, (y + centre + 0x790) << 4, menu->depth);
            TextBox_Draw(listItem(menu, i)->text);
        }
        Frame_SetRect(menu->cursorFrame, menu->x - 0x20, (menu->itemHeight - 12) / 2 + menu->y + menu->cursorY, 0x18, 0xC);
        Dma_AppendCall(static_cast<int>(menu->cursorFrame.address));
        DmaList_QueueClearZ();
    }

    // Empties the text of `item`; removing the last filled item shrinks the list. -1 empties every item.
    void ListMenu_ClearItem(GuestPtr<ListMenu> menu, int item)
    {
        const GuestPtr<char> empty{globals::kListMenuEmptyText};
        if (item == -1)
        {
            for (int i = 0; i < menu->nextItem; ++i)
                if (listItem(menu, i)->text)
                    TextBox_SetText(listItem(menu, i)->text, empty, 1);
            menu->nextItem = 0;
            menu->itemCount = 0;
            return;
        }
        if (listItem(menu, item)->text)
            TextBox_SetText(listItem(menu, item)->text, empty, 1);
        const int last = menu->nextItem - 1;
        if (item == last)
        {
            menu->nextItem = last;
            --menu->itemCount;
        }
    }

    namespace
    {
        // One frame of a list move: the cursor bar moves 4 pixels, or, at the top or bottom of the shown
        // items, the list scrolls; the last frame takes what is left of the step.
        void stepListMove(GuestPtr<ListMenu> menu)
        {
            if (menu->scrollStep > 0) // up
            {
                menu->scrollStep -= 4;
                if (menu->cursorY > 0)
                {
                    menu->cursorY -= 4;
                    if (menu->scrollStep < 0)
                    {
                        menu->cursorY -= menu->scrollStep;
                        menu->scrollStep = 0;
                    }
                }
                else
                {
                    menu->cursorY = 0;
                    if (menu->scroll < 0)
                    {
                        menu->scroll += 4;
                        if (menu->scrollStep < 0)
                        {
                            menu->scroll += menu->scrollStep;
                            menu->scrollStep = 0;
                        }
                    }
                    else
                    {
                        menu->scroll = 0;
                        menu->scrollStep = 0;
                    }
                }
                return;
            }
            menu->scrollStep += 4; // down
            const int shown = menu->itemCount < menu->visibleItems ? menu->itemCount : menu->visibleItems;
            const int lastY = (shown - 1) * menu->itemHeight;
            if (menu->cursorY < lastY)
            {
                menu->cursorY += 4;
                if (menu->scrollStep > 0)
                {
                    menu->cursorY += menu->scrollStep;
                    menu->scrollStep = 0;
                }
                return;
            }
            menu->cursorY = lastY;
            const int lowest = menu->itemHeight * (menu->visibleItems - menu->itemCount);
            if (lowest < menu->scroll)
            {
                menu->scroll -= 4;
                if (menu->scrollStep > 0)
                {
                    menu->scroll -= menu->scrollStep;
                    menu->scrollStep = 0;
                }
            }
            else
            {
                menu->scroll = lowest;
                menu->scrollStep = 0;
            }
        }
    }

    // A list's input for one frame. *choice is the item under the cursor. While a move is under way it goes on;
    // otherwise a cursor past the end goes to the last item, then Cross selects (returns 1, if allowed),
    // Triangle cancels (*choice = -1, returns 1, if allowed), and up or down (with key repeat) start a move of
    // one item, with a sound.
    int ListMenu_HandleInput(GuestPtr<ListMenu> menu, GuestPtr<int32_t> choice)
    {
        if (menu->itemCount == 0)
            return 0;
        *choice = divide(menu->cursorY - menu->scroll, menu->itemHeight);
        if (menu->scrollStep != 0)
        {
            stepListMove(menu);
            return 0;
        }
        const int count = menu->itemCount;
        if (*choice >= count)
        {
            if (count - 1 < menu->visibleItems)
            {
                menu->scroll = 0;
                menu->cursorY = (menu->itemCount - 1) * menu->itemHeight;
            }
            else
            {
                menu->scroll = menu->itemHeight * (menu->visibleItems - count);
                menu->cursorY = (menu->visibleItems - 1) * menu->itemHeight;
            }
        }
        if ((Pad_Pressed(0) & pad::kCross) != 0) // Cross
        {
            if (menu->canSelect == 0)
                return 0;
            Pad_SwallowCross();
            Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
            return 1;
        }
        if ((Pad_Pressed(0) & pad::kTriangle) != 0) // Triangle
        {
            if (menu->canCancel == 0)
                return 0;
            Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
            *choice = -1;
            return 1;
        }
        if ((Pad_GetRepeat() & pad::kUp) != 0) // up
        {
            if (menu->cursorY > 0 || menu->scroll < 0)
            {
                menu->scrollStep = menu->itemHeight;
                Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
            }
            return 0;
        }
        if ((Pad_GetRepeat() & pad::kDown) != 0) // down
        {
            const int shown = menu->itemCount < menu->visibleItems ? menu->itemCount : menu->visibleItems;
            if (menu->cursorY < (shown - 1) * menu->itemHeight || menu->itemHeight * (menu->visibleItems - menu->itemCount) < menu->scroll)
            {
                menu->scrollStep = -menu->itemHeight;
                Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
            }
        }
        return 0;
    }

    // Gives item `item` of the list (the next free one when -1, up to 32) its text box of `columns` by `rows` characters in
    // `style`, unless it has one. `mode` picks the character size: -1 gives (0, 0xB0, 0xB0, 0xC0), 0 gives (0, 0xB0, 0, 0xC0)
    // and any other (0, 0xD0, 0, 0xE0). The item's height (the second word of its 12-byte entry) grows to 12 a row (14 for the other modes)
    // and the boxed item count when this was the next item.
    void ListMenu_AddItems(GuestPtr<ListMenu> menu, int columns, int rows, int mode, int style, int, int item)
    {
        if (item == -1)
            item = menu->boxedItems;
        if (item >= 0x20)
            return;
        const GuestPtr<ListMenuItem> entry = GuestPtr<ListMenuItem>::of(menu->items[0]) + item; // up to 31, as the original
        if (entry->text)
            return;
        const uint32_t memory = sdk::operator_new(0x40u);
        const uint32_t box = memory != 0u ? TextBox_Init(GuestPtr<TextBox>{memory}, columns, rows, style).address : 0u;
        entry->text = GuestPtr<TextBox>{box};
        int height;
        if (mode == -1)
        {
            TextBox_SetCharSize(GuestPtr<TextBox>{box}, 0, 0xB0, 0xB0, 0xC0);
            height = rows * 12;
        }
        else if (mode == 0)
        {
            TextBox_SetCharSize(GuestPtr<TextBox>{box}, 0, 0xB0, 0, 0xC0);
            height = rows * 12;
        }
        else
        {
            TextBox_SetCharSize(GuestPtr<TextBox>{box}, 0, 0xD0, 0, 0xE0);
            height = rows * 14;
        }
        if (entry->textHeight < height)
            entry->textHeight = height;
        if (item == menu->boxedItems)
            menu->boxedItems = item + 1;
    }

    // The 32 item texts and the cursor frame.
    GuestPtr<ListMenu> ListMenu_dtor(GuestPtr<ListMenu> menu, int16_t deleteFlag)
    {
        if (menu)
        {
            for (uint32_t i = 0; i < 32u; ++i)
                lifetime::deleteTextBox(packet::addressOf((GuestPtr<ListMenuItem>::of(menu->items[0]) + static_cast<int32_t>(i))->text));
            lifetime::deleteFrame(menu.field(&ListMenu::cursorFrame).address);
            if (0 < deleteFlag)
                sdk::operator_delete(menu.address);
        }
        return menu;
    }

    // ---- menu windows

    GuestPtr<MenuWin> MenuWin_ctor(GuestPtr<MenuWin> menuwin)
    {
        Widget_ctor(GuestPtr<Widget>::of(menuwin->base));
        menuwin->base.vtable = globals::kMenuWinVtable;
        menuwin->wideList = 0;
        menuwin->model = globals::talkSceneModel.get();
        menuwin->list = GuestPtr<ListMenu>{0};
        menuwin->size = 0;
        return menuwin;
    }

    // Menu windows draw in pass 2 over a cleared Z: the window node for their size, scaled in y by the open
    // (state 1) or close (state 4) timer, and their list once active (state 3).
    void MenuWin_Draw(GuestPtr<MenuWin> menuwin, int pass)
    {
        if (pass != 2 || menuwin->base.state == widget_state::kIdle)
            return;
        DmaList_QueueClearZ();
        const int node = (menuwin->size - 2 < 0 ? 0 : menuwin->size - 2) + 3;
        const GuestPtr<Vec4> matrix = worldMatrix(modelNode(menuwin->model, node));
        Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix}); // identity
        matrix[3].z = -4.4f;
        if (menuwin->base.state == widget_state::kOpening)
            matrix[1].y = menuwin->base.timer;
        else if (menuwin->base.state == widget_state::kClosing)
            matrix[1].y = ps2f(1.0f) - menuwin->base.timer;
        A3DObject_DrawNode(menuwin->model, node);
        if (menuwin->list && menuwin->base.state == widget_state::kActive)
            ListMenu_Draw(menuwin->list);
    }

    // Steps the window's closing by 0.1 (its Step slot); once it is done, the list is deleted and the state goes to 0.
    void MenuWin_Closing(GuestPtr<MenuWin> menuwin)
    {
        if (port::callGuest<int64_t>(menuwin->base.vtable->step, menuwin, ps2f(0.1f)) != 0)
        {
            lifetime::deleteWith(menuwin.field(&MenuWin::list).address, [](uint32_t o) { ListMenu_dtor(GuestPtr<ListMenu>{o}, 1); });
            menuwin->base.state = widget_state::kIdle;
        }
    }

    // Opens the menu window: a list menu of `count` items (at most 4 except for menu -0x7D1, which keeps its count and a wider
    // list) and the window open (wideList: 1 for -0x7D1, else 0; except for menus -0x7D5 and -0x7D2 the list's canCancel is
    // cleared).
    void MenuWin_Open(GuestPtr<MenuWin> menuwin, int menuId, int count)
    {
        const uint32_t w = menuwin.address;
        Widget_Open(GuestPtr<Widget>{w});
        if (menuId == -0x7D1)
        {
            const uint32_t memory = sdk::operator_new(0x2A0u);
            uint32_t list = 0u;
            if (memory != 0u)
                list = ListMenu_ctor(GuestPtr<ListMenu>{memory}, count, 0xC, 0x136, 0xB4, 0x8A, 0xFF0000).address;
            menuwin->list = GuestPtr<ListMenu>{list};
            menuwin->size = count;
            menuwin->wideList = 1;
            return;
        }
        if (count >= 5)
            count = 4;
        menuwin->size = count;
        const uint32_t memory = sdk::operator_new(0x2A0u);
        uint32_t list = 0u;
        if (memory != 0u)
            list = ListMenu_ctor(GuestPtr<ListMenu>{memory}, menuwin->size, 0xC, 0x11D, 0xC8, 0x8A, 0xFF0000).address;
        menuwin->list = GuestPtr<ListMenu>{list};
        if (menuId != -0x7D5 && menuId != -0x7D2)
            menuwin->list->canCancel = 0;
        menuwin->wideList = 0;
    }

    // Adds a line to the menu window's list: the list gets an item of 13 columns (14 when the window is open) by 1 row, style -2.
    void MenuWin_FillItems(GuestPtr<MenuWin> menuwin, GuestPtr<char> item)
    {
        const GuestPtr<ListMenu> list{menuwin->list.address};
        ListMenu_AddItems(list, menuwin->wideList == 0 ? 0xD : 0xE, 1, -1, -2, 0, -1);
        ListMenu_SetItemText(menuwin->list, item, -1);
    }

    void MenuWin_Opening(GuestPtr<MenuWin> menuwin)
    {
        if (widgetStep(GuestPtr<Widget>::of(menuwin->base), 0.1f) != 0)
            menuwin->base.state = widget_state::kActive;
    }

    // The menu window's update: a pressed choice runs the close slot.
    void MenuWin_Update(GuestPtr<MenuWin> menuwin)
    {
        if (ListMenu_HandleInput(menuwin->list, GuestPtr<int32_t>::of(menuwin->choice)) != 0)
            port::callGuest<void>(menuwin->base.vtable->close, menuwin);
    }

    // The list menu (list), then the widget below.
    GuestPtr<MenuWin> MenuWin_dtor(GuestPtr<MenuWin> menuwin, int16_t deleteFlag)
    {
        if (menuwin)
        {
            menuwin->base.vtable = globals::kMenuWinVtable;
            lifetime::deleteWith(menuwin.field(&MenuWin::list).address, [](uint32_t o) { ListMenu_dtor(GuestPtr<ListMenu>{o}, 1); });
            Widget_dtor(GuestPtr<Widget>{menuwin.address}, 0);
            if (0 < deleteFlag)
                sdk::operator_delete(menuwin.address);
        }
        return menuwin;
    }

    // ---- notices: one line (text) centred by its length for 300 frames, an optional second line

    // The notice line: two single-row text boxes of 25 columns (text and text2), nothing shown (id -1, no second line).
    GuestPtr<Notice> Notice_ctor(GuestPtr<Notice> notice)
    {
        notice->text = GuestPtr<TextBox>{lifetime::newTextBox(0x19, 1, -1)};
        TextBox_SetPos(notice->text, 0x7740, 0x84E0, -1);
        TextBox_SetCharSize(notice->text, 0, 0xD0, 0, 0xE0);
        notice->id = -1;
        notice->text2 = GuestPtr<TextBox>{lifetime::newTextBox(0x19, 1, -1)};
        TextBox_SetPos(notice->text2, 0x72E0, 0x8540, -1);
        TextBox_SetCharSize(notice->text2, 0, 0xB0, 0, 0xC0);
        notice->secondLine = 0;
        return notice;
    }

    void Notice_Draw(GuestPtr<Notice> notice)
    {
        if (notice->id != -1)
            TextBox_Draw(notice->text);
        if (notice->secondLine != 0)
            TextBox_Draw(notice->text2);
    }

    // Counts the shown notice down and hides it when the time is up.
    void Notice_Tick(GuestPtr<Notice> notice)
    {
        if (notice->id == -1)
            return;
        if (--notice->timer < 1)
        {
            notice->id = -1;
            notice->secondLine = 0;
        }
    }

    void Notice_Clear(GuestPtr<Notice> notice)
    {
        notice->id = -1;
        notice->secondLine = 0;
    }

    namespace
    {
        // The x that centres `length` characters (13 units each, in 1/16 pixel from 0x800).
        int noticeX(int length, bool unsignedShift)
        {
            const int32_t width = length * 26;
            const int32_t half = unsignedShift ? static_cast<int32_t>(static_cast<uint32_t>(width) >> 2) : width / 4;
            return (0x800 - half) << 4;
        }
    }

    // Notice `id` from the notice texts (48 bytes each from 0x1B81E0).
    void Notice_Show(GuestPtr<Notice> notice, int id)
    {
        notice->id = id;
        TextBox_SetText(notice->text, GuestPtr<char>{globals::kNoticeTexts + 48u * static_cast<uint32_t>(notice->id)}, 0);
        notice->timer = 300;
        const int length = sdk::strlen(globals::kNoticeTexts + 48u * static_cast<uint32_t>(notice->id));
        TextBox_SetPos(notice->text, noticeX(length, false), 0x84E0, -1);
    }

    void Notice_ShowText(GuestPtr<Notice> notice, GuestPtr<char> text)
    {
        notice->id = -2;
        TextBox_SetText(notice->text, text, 0);
        notice->timer = 300;
        TextBox_SetPos(notice->text, noticeX(sdk::strlen(text.address), false), 0x84E0, -1);
    }

    // A higher line and a second text below it.
    void Notice_ShowCentered(GuestPtr<Notice> notice, GuestPtr<char> text, int second)
    {
        notice->id = -2;
        TextBox_SetText(notice->text, text, 0);
        notice->timer = 300;
        TextBox_SetPos(notice->text, noticeX(sdk::strlen(text.address), true), 0x8440, -1);
        TextBox_SetText(notice->text2, GuestPtr<char>{static_cast<uint32_t>(second)}, 0);
        notice->secondLine = 1;
    }

    GuestPtr<Notice> Notice_dtor(GuestPtr<Notice> notice, int16_t deleteFlag)
    {
        if (notice)
        {
            lifetime::deleteTextBox(notice.address + 8u);
            lifetime::deleteTextBox(notice.field(&Notice::text2).address);
            if (0 < deleteFlag)
                sdk::operator_delete(notice.address);
        }
        return notice;
    }

    // ---- the name entry (state, slideFrames, restHeight, boardMatrix)

    namespace
    {
        // NameEntry.state
        enum : int32_t
        {
            kEntryShut = 0,
            kEntryOpen = 1,
            kEntryDone = 2,
            kEntrySlidesIn = 3,
            kEntrySlidesOut = 4,
        };
    }

    // The name entry window: its texts, then the board placed at restHeight and z -4.4 (the marker takes the same z) and the
    // place kept in boardPlace.
    GuestPtr<NameEntry> NameEntry_ctor(GuestPtr<NameEntry> entry)
    {
        entry->vtable = globals::kNameEntryVtable;
        NameEntry_CreateTexts(entry);
        entry->boardMatrix[3].y = entry->restHeight;
        entry->boardMatrix[3].z = -4.4f;
        entry->markerMatrix[3].z = entry->boardMatrix[3].z;
        entry->boardPlace[0] = entry->boardMatrix[3].x;
        entry->boardPlace[1] = entry->boardMatrix[3].y;
        entry->boardPlace[2] = entry->boardMatrix[3].z;
        entry->state = kEntryShut;
        return entry;
    }

    void NameEntry_Close(GuestPtr<NameEntry> entry)
    {
        if (entry->state == kEntryShut)
            return;
        entry->slideFrames = 25;
        entry->state = entry->noSlide != 0 ? kEntryShut : kEntrySlidesOut;
    }

    // States 3 and 4 slide the panel in (26 frames, then input) and out (to closed); state 1 takes input. Returns
    // the state.
    int NameEntry_Update(GuestPtr<NameEntry> entry)
    {
        const int32_t state = entry->state;
        if (state == kEntryOpen)
        {
            NameEntry_HandleInput(entry);
            return entry->state;
        }
        if (state != kEntrySlidesIn && state != kEntrySlidesOut)
            return entry->state;
        const ps2f height = ps2f(0.3f) + ps2f(static_cast<float>(entry->restHeight)) -
                            ps2f(0.012f) * fromInt(entry->slideFrames);    // 0.012 per frame
        entry->boardMatrix[3].y = static_cast<float>(height);
        if (entry->state == kEntrySlidesIn)
        {
            entry->slideFrames = entry->slideFrames + 1;
            if (entry->slideFrames >= 26)
                entry->state = kEntryOpen;
        }
        else
        {
            entry->slideFrames = entry->slideFrames - 1;
            if (entry->slideFrames < 0)
                entry->state = kEntryShut;
        }
        return entry->state;
    }

    // Draws the name entry (state; 0 draws nothing, 1 is typing, else only the board model): the typed name
    // padded to its length (maxLength) with filler glyphs (0x1B8038), the character under the cursor (length)
    // blinking between a space and '*' at the 16th frame of its 32-frame cycle (blink); every ten frames the scrolling
    // line (position hintScroll, text hint, shown ten characters wide) moves on a character; then the text boxes, the board
    // model's meshes (the cursor too while the cycle is before frame 16) and the name box.
    void NameEntry_Draw(GuestPtr<NameEntry> entry)
    {
        if (entry->state == kEntryShut)
            return;
        port::GuestFrame<0x150> frame;
        const uint32_t sp = frame.ptr().address;
        const GuestPtr<char> name{sp + 0x30u}, scroll{sp + 0x50u};
        DmaList_QueueClearZ();
        const auto model = [entry] { return entry->model; };
        const auto mesh = [&](GuestPtr<Vec4> matrix, int index) {
            Instance_DrawMesh(model(), matrix, GuestPtr<Vec4>{globals::kDefaultColour}, index, 0);
        };
        if (entry->state == kEntryOpen)
        {
            if ((static_cast<uint32_t>(entry->blink) & 0xFu) == 0)
            {
                sdk::strcpy(name.address, port::guest(entry->name));
                for (int length = sdk::strlen(port::guest(entry->name)); length < static_cast<int>(entry->maxLength); ++length)
                    sdk::strcat(name.address, globals::kNameEntryMark);
                if (entry->blink == 0x10)
                {
                    const uint32_t cursor = name.address + static_cast<uint32_t>(entry->length);
                    if (port::load<int8_t>(cursor) != 0)
                        port::store<int8_t>(cursor, port::load<int8_t>(cursor) == ' ' ? '*' : ' ');
                }
                TextBox_SetText(entry->nameText, name, 1);
            }
            if (entry->hintScroll >= 0)
            {
                entry->hintStep = static_cast<uint8_t>(entry->hintStep + 1);
                if (entry->hintStep > 9)
                {
                    entry->hintStep = 0;
                    sdk::strcpy(scroll.address, port::guest(entry->hint) + static_cast<uint32_t>(entry->hintScroll));
                    sdk::strcat(scroll.address, port::guest(entry->hint));
                    port::store<uint8_t>(scroll.address + 10u, 0);
                    TextBox_SetText(entry->hintText, scroll, 1);
                    entry->hintScroll = entry->hintScroll + 1;
                    if (static_cast<uint32_t>(sdk::strlen(port::guest(entry->hint))) <= static_cast<uint32_t>(entry->hintScroll))
                        entry->hintScroll = 0;
                }
            }
            TextBox_Draw(entry->hintText);
            TextBox_Draw(entry->lineText);
            mesh(entry->boardMatrix, 0);
            TextBox_Draw(entry->keysText);
            if (entry->blink < 0x10)
                mesh(entry->markerMatrix, 1);
            if (entry->moreAbove != 0)
                mesh(entry->boardMatrix, 3);
            if (entry->moreBelow != 0)
                mesh(entry->boardMatrix, 2);
            mesh(entry->boardMatrix, 4);
            TextBox_Draw(entry->nameText);
        }
        else
            mesh(entry->boardMatrix, 0);
        entry->blink = entry->blink + 1;
        if (entry->blink >= 0x20)
            entry->blink = 0;
    }

    // Opens the name entry: the keyboard set (`mode`, the text pointer table at 0x1B13E0), the name length (up to 24,
    // maxLength) with the name cleared or taken from `text`, the scrolling hint (`hint`, else empty; scrolled when
    // longer than 10 characters), the cursor at the end of the name, the state (3 when `noSlide` is 0, else 1) with the
    // board model placed (the y of its matrix, 0.3 lower in state 3), the keyboard text from its first line (6
    // characters a line) and the arrows for more lines above and below (moreAbove, moreBelow).
    void NameEntry_Setup(GuestPtr<NameEntry> entry, uint32_t mode, uint8_t maxLength, int noSlide, int hint, GuestPtr<char> text)
    {
        const auto empty = [] { return GuestPtr<char>{globals::kNameEntryEmptyText}; };
        entry->keySet = static_cast<int32_t>(mode & 0xFFu);
        entry->blink = 0;
        if (maxLength > 0x18)
            maxLength = 0x18;
        entry->maxLength = maxLength;
        for (int i = 0; i < maxLength + 1; ++i)
            entry->name[i] = static_cast<char>(0);
        entry->noSlide = noSlide;
        entry->slideFrames = 0;
        entry->moreAbove = 0;
        entry->moreBelow = 0;
        sdk::strcpy(port::guest(entry->hint), hint == 0 ? globals::kNameEntryEmptyText : static_cast<uint32_t>(hint));
        entry->hintStep = 0;
        GuestPtr<TextBox> shown;
        if (static_cast<uint32_t>(sdk::strlen(port::guest(entry->hint))) < 0xB)
        {
            entry->hintScroll = -1;
            TextBox_SetText(entry->hintText, GuestPtr<char>{port::guest(entry->hint)}, 1);
            shown = entry->nameText;
        }
        else
        {
            entry->hintScroll = 0;
            entry->hintStep = 1; // the first scroll step only counts (it moves every tenth frame)
            shown = entry->nameText;
        }
        TextBox_SetText(shown, empty(), 0);
        if (!text)
            TextBox_SetText(entry->nameText, empty(), 0);
        else
        {
            sdk::strcpy(port::guest(entry->name), text.address);
            TextBox_SetText(entry->nameText, GuestPtr<char>{port::guest(entry->name)}, 1);
        }
        entry->length = sdk::strlen(port::guest(entry->name));
        if (static_cast<int32_t>(entry->maxLength) <= entry->length)
            entry->length = entry->length - 1;
        for (int length = sdk::strlen(port::guest(entry->name)); length < static_cast<int>(entry->maxLength); ++length)
            TextBox_AppendText(entry->nameText, GuestPtr<char>{globals::kNameEntryMark}, 0);
        if (entry->noSlide == 0)
        {
            entry->boardMatrix[3].y = static_cast<float>(ps2f(static_cast<float>(entry->restHeight)) + ps2f(0.3f));
            entry->state = kEntrySlidesIn;
        }
        else
        {
            entry->boardMatrix[3].y = entry->restHeight;
            entry->state = kEntryOpen;
        }
        TextBox_SetText(entry->lineText, empty(), 0);
        entry->column = 0;
        entry->row = 0;
        entry->firstRow = 0;
        const uint32_t keys = port::load<uint32_t>(globals::kNameEntryKeySets + 4u * static_cast<uint32_t>(entry->keySet));
        entry->keyCount = sdk::strlen(keys);
        entry->rows = entry->keyCount / 6;
        if (entry->keyCount % 6 != 0)
            entry->rows = entry->rows + 1;
        TextBox_SetText(entry->keysText, GuestPtr<char>{keys + 6u * static_cast<uint32_t>(entry->firstRow)}, 1);
        entry->markerMatrix[3].x = entry->markerX;
        entry->markerMatrix[3].y = entry->markerY;
        entry->moreAbove = entry->firstRow != 0 ? 1 : 0;
        entry->moreBelow = entry->firstRow + 4 < entry->rows ? 1 : 0;
    }

    // One frame of the name entry. The keyboard is a grid of 6 columns (column the cursor column, row its row, firstRow
    // the first row shown of the `rows`, 4 shown) over the keys of the set at 0x1B13E0 (keySet; keyCount keys; a key
    // byte of 0xFF is "done", 0xFE a space, 0xFD a delete). Held directions (the pad's repeat bits) move the cursor
    // (up and down scroll the key text and set the arrows moreAbove / moreBelow), the square-like bits 8 and 2 step over or put
    // a space, 4 and 1 delete, and then the pressed buttons: 0x40 types the key under the cursor, 0x10 finishes
    // (state becomes 2). The name is in name with its length in length (at most maxLength); blink restarts
    // the cursor blink. The marker (markerMatrix) follows the cursor column (0.016 a column) and row (0.0227 a row)
    // from the bases markerX / markerY.
    void NameEntry_HandleInput(GuestPtr<NameEntry> entry)
    {
        bool moved = false, stayed = false;
        const uint32_t pressed = Pad_Pressed(0);
        const uint32_t repeat = static_cast<uint32_t>(Pad_GetRepeat());
        const auto click = [&](int sound) { Sound_PlaySe(sound, 0, 0x3C, 0.0f, 0.0f); };
        const auto keys = [&] { return port::load<uint32_t>(globals::kNameEntryKeySets + 4u * static_cast<uint32_t>(entry->keySet)); };
        const auto arrows = [&] {
            entry->moreAbove = entry->firstRow != 0 ? 1 : 0;
            entry->moreBelow = entry->firstRow + 4 < entry->rows ? 1 : 0;
        };
        const auto keysText = [&] { TextBox_SetText(entry->keysText, GuestPtr<char>{keys() + 6u * static_cast<uint32_t>(entry->firstRow)}, 1); };
        // A space: step over the character under the cursor, or put a space at the end if there is room.
        const auto space = [&] {
            if (entry->name[entry->length] != 0)
            {
                entry->blink = 0;
                entry->length = entry->length + 1;
            }
            else if (entry->length < entry->maxLength)
            {
                entry->blink = 0;
                const int32_t at = entry->length;
                entry->length = at + 1;
                entry->name[at] = static_cast<char>(' ');
            }
            if (!(entry->length < entry->maxLength))
                entry->length = entry->length - 1;
            click(0);
        };
        const auto erase = [&] {
            entry->length = sdk::strlen(port::guest(entry->name));
            const int32_t at = entry->length;
            if (at == 0)
                return;
            entry->length = at - 1;
            entry->name[at - 1] = static_cast<char>(0);
            entry->blink = 0;
            click(0);
        };
        if ((repeat & 0x1000u) != 0)
        {
            if (entry->row != 0)
            {
                entry->blink = 0;
                entry->row = entry->row - 1;
                if (entry->row < entry->firstRow)
                {
                    entry->firstRow = entry->firstRow - 1;
                    keysText();
                }
                else
                    stayed = true;
                arrows();
                click(0);
            }
        }
        else if ((repeat & 0x4000u) != 0)
        {
            if (entry->row + 1 < entry->rows)
            {
                entry->blink = 0;
                entry->row = entry->row + 1;
                if (!(entry->column + entry->row * 6 < entry->keyCount))
                {
                    moved = true;
                    entry->column = remainder(entry->keyCount - 1, 6);
                }
                if (entry->row < entry->firstRow + 4)
                    stayed = true;
                else
                {
                    entry->firstRow = entry->firstRow + 1;
                    keysText();
                }
                arrows();
                click(0);
            }
        }
        else if ((repeat & 0x8000u) != 0)
        {
            entry->blink = 0;
            entry->column = entry->column - 1;
            if (entry->column < 0)
            {
                entry->column = 5;
                if (!(entry->column + entry->row * 6 < entry->keyCount))
                    entry->column = remainder(entry->keyCount - 1, 6);
            }
            click(0);
            moved = true;
        }
        else if ((repeat & 0x2000u) != 0)
        {
            entry->blink = 0;
            entry->column = entry->column + 1;
            if (!(entry->column < 6))
                entry->column = 0;
            if (!(entry->column + entry->row * 6 < entry->keyCount))
                entry->column = 0;
            click(0);
            moved = true;
        }
        else if ((repeat & 8u) != 0 || (repeat & 2u) != 0)
            space();
        else if ((repeat & 4u) != 0 || (repeat & 1u) != 0)
            erase();
        else if ((pressed & pad::kCross) != 0)
        {
            const uint32_t key = keys() + static_cast<uint32_t>(entry->column + entry->row * 6);
            const uint8_t code = port::load<uint8_t>(key);
            if (code == 0xFF)
            {
                entry->state = kEntryDone;
                click(1);
            }
            else if (code == 0xFE)
                space();
            else if (code == 0xFD)
                erase();
            else if (entry->length < entry->maxLength)
            {
                entry->blink = 0;
                const int32_t at = entry->length;
                entry->length = at + 1;
                entry->name[at] = static_cast<char>(port::load<uint8_t>(key));
                if (!(entry->length < entry->maxLength))
                    entry->length = entry->length - 1;
                click(0);
            }
        }
        else if ((pressed & pad::kTriangle) != 0)
        {
            click(1);
            entry->state = kEntryDone;
        }
        if (moved)
        {
            entry->markerMatrix[3].x = static_cast<float>(ps2f(static_cast<float>(entry->markerX)) + ps2f(0.016f) * fromInt(entry->column));
        }
        if (stayed)
        {
            entry->markerMatrix[3].y = static_cast<float>(ps2f(static_cast<float>(entry->markerY)) + ps2f(0.0227f) * fromInt(entry->row - entry->firstRow));
        }
    }

    // The four text boxes of the name entry window (hintText 16 by 1, keysText 3 by 4 with larger glyphs, nameText 12 by 1 and
    // lineText 16 by 1, all at depth 0x10001000), and the model it shows: the shared model (0x1F3B6C, model), its matrix
    // (boardMatrix) and the world matrix of its node 1 (markerMatrix), set to the one at 0x1B2550 moved to markerX, markerY and
    // the board's z.
    void NameEntry_CreateTexts(GuestPtr<NameEntry> entry)
    {
        const auto box = [&](GuestPtr<TextBox> &field, int columns, int rows, int style, int x, int y) {
            field = GuestPtr<TextBox>{lifetime::newTextBox(columns, rows, style)};
            TextBox_SetPos(field, x, y, 0x10001000);
        };
        box(entry->hintText, 0x10, 1, -1, 0x71E0, 0x7CB0);
        box(entry->keysText, 3, 4, -2, 0x7200, 0x7E20);
        TextBox_SetCharSize(entry->keysText, 0x150, 0xD0, 0x150, 0xE0);
        box(entry->nameText, 0xC, 1, -1, 0x7DA0, 0x8120);
        box(entry->lineText, 0x10, 1, -1, 0x7D30, 0x7FD0);
        entry->model = globals::nameEntryModel.get();
        entry->boardMatrix = entry->model.field(&A3DObject::matrix);
        entry->markerMatrix = worldMatrix(modelNode(entry->model, 1));
        entry->restHeight = 0.0f;
        entry->markerX = 0.008f;
        entry->markerY = 0.003f;
        Mat4_Copy(entry->markerMatrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
        entry->markerMatrix[3].x = entry->markerX;
        entry->markerMatrix[3].y = entry->markerY;
        entry->markerMatrix[3].z = entry->boardMatrix[3].z;
    }

    GuestPtr<NameEntry> NameEntry_dtor(GuestPtr<NameEntry> entry, int16_t deleteFlag)
    {
        if (entry)
        {
            entry->vtable = globals::kNameEntryVtable;
            for (uint32_t offset = 4u; offset <= 0x10u; offset += 4u)
                lifetime::deleteTextBox(entry.address + offset);
            if (0 < deleteFlag)
                sdk::operator_delete(entry.address);
        }
        return entry;
    }

    // ---- the minimap

    // The laptop minimap: its frame and map models (0x1F3B18, 0x1F3B14), every cell set to colour 1 (both
    // nibbles), and the packet of the map image built.
    GuestPtr<Minimap> Minimap_ctor(GuestPtr<Minimap> minimap)
    {
        BaseObject_ctor(static_cast<int>(minimap.address));
        minimap->model = globals::minimapModel.get();
        minimap->frameModel = globals::minimapFrameModel.get();
        minimap->frameModel->matrix[3].x = 1.8f;
        minimap->frameModel->matrix[3].y = 1.0f;
        minimap->frameModel->matrix[3].z = 2.2f;
        minimap->blink = 0;
        for (uint8_t &cell : minimap->cells)
            cell = 0x11;
        Minimap_BuildPacket(minimap);
        return minimap;
    }

    // Marks a size x size block from `tile` on the minimap: one nibble per tile, two tiles per byte (even x
    // in the high nibble). Every 32nd row and column stays a grid line (colour 7, high nibbles only). With
    // `keepHigher` set, a tile only takes a colour above the one it has.
    void Minimap_Plot(GuestPtr<Minimap> minimap, uint32_t tile, int size, int colour, int keepHigher)
    {
        const GuestPtr<uint8_t> nibbles = GuestPtr<uint8_t>{minimap.address};
        for (int row = 0; row < size; ++row)
        {
            const uint32_t z = static_cast<uint32_t>((static_cast<int>(tile & 0xFFFFu) >> 7) + row);
            int linear = static_cast<int>((tile & 0x7Fu) + z * 0x80u);
            for (int col = 0; col < size; ++col, ++linear)
            {
                uint8_t &cell = nibbles[linear / 2];
                const uint32_t x = (tile & 0x7Fu) + static_cast<uint32_t>(col);
                if ((x & 1u) == 0)
                {
                    if ((x & 0x1Fu) == 0 || (z & 0x1Fu) == 0)
                        cell = static_cast<uint8_t>((cell & 0x0F) | 0x70);
                    else if (keepHigher == 0 || (cell & 0xF0) < colour << 4)
                        cell = static_cast<uint8_t>((cell & 0x0F) | static_cast<uint8_t>(colour << 4));
                }
                else if (keepHigher == 0 || (cell & 0x0F) < colour)
                    cell = static_cast<uint8_t>((cell & 0xF0) | static_cast<uint8_t>(colour));
            }
        }
    }

    // The laptop's minimap model follows the camera: turned by `angle`, moved against the camera's x and z.
    void Minimap_SetView(GuestPtr<Minimap> minimap, GuestPtr<ps2f> camera, ps2f angle)
    {
        const GuestPtr<Vec4> matrix = GuestPtr<Vec4>::of(minimap->model->matrix[0]);
        sdk::sceVu0RotMatrixZ(matrix.address, globals::kIdentityMatrix, angle); // from the identity
        matrix[3].z = 2.0f;
        matrix[3].x = ps2f(1.75f) - ps2f(0.0105f) * camera[0];
        matrix[3].y = ps2f(1.02f) + ps2f(0.0105f) * camera[2];
    }

    // The minimap's DMA packet: the 16-colour palette at 0x1AF180 (8 x 2) to GS block 0x1E00, the cells as a
    // 128 x 128 4-bit image to block 0x1E01, a texture flush, then the map drawn as one sprite: GS state (A+D
    // 0x56), grey, TEX0 (PSMT4 128 x 128, CLUT at 0x1E00) and two (ST, XYZ2) corners.
    void Minimap_BuildPacket(GuestPtr<Minimap> minimap)
    {
        constexpr uint64_t kTex0 = 0x1E01ull | (2ull << 14) | (0x14ull << 20) | (7ull << 26) | (7ull << 30) | (1ull << 34) |
                                   (0x1E00ull << 37) | (2ull << 61);
        packet::emitWords(minimap.field(&Minimap::packet).as<uint32_t>(),
                  {0x10000006, 0, 0x11000000, 0x50000006,
                   4, 0x10000000, 0xE, 0,
                   0, 0, 0x51, 0,
                   8, 2, 0x52, 0,
                   0, 0x11E00, 0x50, 0,
                   0, 0, 0x53, 0,
                   0x8004, 0x08000000, 0, 0,
                   0x30000004, globals::kMinimapUpload & 0x7FFFFFFFu, 0, 0x50000004,
                   0x10000006, 0, 0x11000000, 0x50000006,
                   4, 0x10000000, 0xE, 0,
                   0, 0, 0x51, 0,
                   0x80, 0x80, 0x52, 0,
                   0, 0x14021E01, 0x50, 0,
                   0, 0, 0x53, 0,
                   0x8200, 0x08000000, 0, 0,
                   0x30000200, minimap.address & 0x7FFFFFFFu, 0, 0x50000200,
                   0x10000002, 0, 0, 0x50000002,
                   0x8001, 0x10000000, 0xE, 0,
                   0, 0, 0x3F, 0,
                   0x10000008, 0, 0x11000000, 0x50000008,
                   0x8007, 0x10000000, 0xE, 0,
                   0x56, 0, 0, 0,
                   0x80808080u, 0x3F800000, 1, 0,
                   static_cast<uint32_t>(kTex0), static_cast<uint32_t>(kTex0 >> 32), 6, 0,
                   0x3F800000, 0x3F800000, 2, 0,
                   0x812087A0u, 0x10, 5, 0,
                   0, 0, 2, 0,
                   0x85809060u, 0x10, 5, 0,
                   0x60000000, 0, 0, 0});
    }

    // Two colours of the map image's palette (0x1AF1A4, 0x1AF1A8) blink, every 32 and every 8 frames.
    void Minimap_Draw(GuestPtr<Minimap> minimap)
    {
        const uint32_t blink = static_cast<uint32_t>(++minimap->blink);
        if ((blink & 0x1Fu) == 0)
            port::store<uint32_t>(globals::kMinimapBlinkA, (blink & 0x20u) != 0 ? 0x6000C0C0u : 0x60545AA3u);
        if ((blink & 7u) == 0)
            port::store<uint32_t>(globals::kMinimapBlinkB, (blink & 8u) != 0 ? 0x6000F0F0u : 0x60545AA3u);
        A3DObject_Draw(minimap->frameModel);
        Dma_AppendCall(static_cast<int>(GuestPtr<uint8_t>::of(minimap->packet[0]).address));
        A3DObject_Draw(minimap->model);
    }

    GuestPtr<Minimap> Minimap_DeletingDtor(GuestPtr<Minimap> minimap, int16_t deleteFlag)
    {
        if (minimap)
        {
            BaseObject_dtor(static_cast<int>(minimap.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(minimap.address);
        }
        return minimap;
    }

    // ---- the status panel

    // The status panel: the panel model (0x1F3B0C, model) with its light moved (0xBF47AE14, 0xBF051EB8, 0xC02CCCCD at the
    // model's +0x40), the panel's draw packet built at the packet buffer's position, the alert model (alertModel from 0x1F3B00),
    // the 0x90-byte image transfer packet of the alert (packet, data at 0x1AF370), four text boxes of the detail view (text[0],
    // text[2] and text[1] of 12 columns and text[3] of 5, the last with the text at 0x1B6550) and the detail model (detailModel
    // from 0x1F3B34).
    GuestPtr<StatusPanel> StatusPanel_ctor(GuestPtr<StatusPanel> panel)
    {
        const uint32_t p = panel.address;
        BaseObject_ctor(static_cast<int>(p));
        panel->model = globals::statusPanelModel.get();
        const GuestPtr<A3DObject> model = panel->model;
        model->matrix[3].x = -0.78f;
        model->matrix[3].y = -0.52f;
        model->matrix[3].z = -2.7f;
        PacketBuf_Seek(static_cast<int>(StatusPanel_BuildPacket(panel, GuestPtr<uint32_t>{static_cast<uint32_t>(PacketBuf_Tell())}).address));
        panel->alertModel = globals::statusAlertModel.get();
        const uint32_t words[] = {0x10000006u, 0u, 0x11000000u, 0x50000006u,
                                  4u, 0x10000000u, 0xEu, 0u,
                                  0u, 0u, 0x51u, 0u,
                                  8u, 2u, 0x52u, 0u,
                                  0u, 0x13F7Bu, 0x50u, 0u,
                                  0u, 0u, 0x53u, 0u,
                                  0x8004u, 0x08000000u, 0u, 0u,
                                  0x30000004u, globals::kAlertColours, 0u, 0x50000004u,
                                  0x60000000u, 0u, 0u, 0u};
        for (uint32_t i = 0; i < 36u; ++i)
            port::store<uint32_t>(p + 4u * i, words[i]);
        const auto box = [&](uint32_t field, int columns, int rows, int x, int y) {
            port::store<uint32_t>(p + field, lifetime::newTextBox(columns, rows, -2));
            const GuestPtr<TextBox> text{port::load<uint32_t>(p + field)};
            TextBox_SetPos(text, x, y, -0x100000);
            TextBox_SetCharSize(text, 0, 0, 0xB0, 0);
        };
        box(0xA0, 0xC, 8, 0x8140, 0x7CC0);
        box(0xA8, 0xC, 1, 0x8140, 0x8280);
        box(0xA4, 0xC, 1, 0x8140, 0x8350);
        box(0xAC, 5, 1, 0x8140, 0x8420);
        TextBox_SetText(panel->text[3], GuestPtr<char>{globals::kStatusTextStrength}, 0);
        panel->detailModel = globals::statusDetailModel.get();
        panel->detail = 0;
        panel->alert = 0;
        panel->infoFrames = 0;
        return panel;
    }

    namespace
    {
        // Node `node` of the model, unrotated and unscaled at (x, y, z).
        void placeNode(GuestPtr<A3DObject> model, int node, ps2f x, ps2f y, ps2f z)
        {
            const GuestPtr<Vec4> matrix = worldMatrix(modelNode(model, node));
            Mat4_Copy(matrix, GuestPtr<Vec4>{globals::kIdentityMatrix});
            matrix[3].x = x;
            matrix[3].y = y;
            matrix[3].z = z;
        }
    }

    // The status panel: in the detail view, node 0x15 of the detail model with the four text boxes, then node 0
    // and one more node per mark; then the panel model after a depth clear and, during an alert, the flashing
    // packet and the alert model.
    void StatusPanel_Draw(GuestPtr<StatusPanel> panel)
    {
        if (panel->detail != 0)
        {
            placeNode(panel->detailModel, 0x15, 0.18f, -0.04f, -4.28f);
            A3DObject_DrawNode(panel->detailModel, 0x15);
            for (int i = 0; i < 4; ++i)
                TextBox_Draw(panel->text[i]);
            placeNode(panel->detailModel, 0, 0.145f, 0.14f, -4.4f);
            A3DObject_DrawNode(panel->detailModel, 0);
            for (int i = 0; i < panel->markCount; ++i)
            {
                placeNode(panel->detailModel, i + 1, 0.145f, 0.14f, -4.4f);
                A3DObject_DrawNode(panel->detailModel, i + 1);
            }
        }
        DmaList_QueueClearZ();
        Dma_AppendCall(static_cast<int>(panel->panelPacket));
        A3DObject_Draw(panel->model);
        if (panel->alert == 0)
            return;
        // The colours move one entry along. The copy runs downwards through the table it reads from, so, as in
        // the original, entry 0's colour drops out and entries 0 and 1 both take entry 14's.
        int dest = 0;
        for (int source = 14; source >= 0; --source)
        {
            port::store<uint32_t>(globals::kAlertColours + 4u * static_cast<uint32_t>(dest),
                                  port::load<uint32_t>(globals::kAlertColours + 4u * static_cast<uint32_t>(source)));
            if (--dest < 0)
                dest = 14;
        }
        Dma_AppendCall(static_cast<int>(panel.address));
        A3DObject_Draw(panel->alertModel);
    }

    // The status panel's packet at `packet` (kept in panelPacket): grey RGBAQ, TEX0 for its 256 x 128 8-bit texture
    // at block 0x3F7C (palette at 0x3FFC, CLUT load 1), PRIM textured sprite, then the table's 19 sprites at
    // depth 0xFFF000, with the colour set again before the 16th and 19th; a ret ends it. Returns the address
    // after it.
    GuestPtr<uint32_t> StatusPanel_BuildPacket(GuestPtr<StatusPanel> panel, GuestPtr<uint32_t> packet)
    {
        panel->panelPacket = packet.address;
        const uint64_t tex0 = 0x3F7Cu | (4ull << 14) | (0x13ull << 20) | (static_cast<uint64_t>(Math_Log2(0x100) & 0xF) << 26) |
                              (static_cast<uint64_t>(Math_Log2(0x80) & 0xF) << 30) | (1ull << 34) | (0x3FFCull << 37) | (1ull << 61);
        const uint32_t header[20] = {
            0x10000053u, 0, 0x11000000u, 0x50000053u,                                 // cnt 0x53; VIF flush, direct 0x53
            0x00008052u, 0x10000000u, 0x0000000Eu, 0,                                 // GIF tag: 0x52 loops, eop, A+D
            0x80808080u, 0x3F800000u, 0x01u, 0,                                       // RGBAQ: grey, Q 1
            static_cast<uint32_t>(tex0), static_cast<uint32_t>(tex0 >> 32), 0x06u, 0, // TEX0_1
            0x16u, 0, 0, 0,                                                           // PRIM: textured sprite
        };
        GuestPtr<uint32_t> p = packet;
        for (int32_t i = 0; i < 20; ++i)
            p[i] = header[i];
        p = p + 20;
        const auto put = [&](uint32_t a, uint32_t b, uint32_t reg) {
            p[0] = a;
            p[1] = b;
            p[2] = reg;
            p[3] = 0;
            p = p + 4;
        };
        for (uint32_t i = 0; i < 19; ++i)
        {
            if (i == 15 || i == 18)
                put(0x80808080u, 0x3F800000u, 0x01u);
            const GuestPtr<uint32_t> sprite{globals::kStatusPanelSprites + 0x20u * i};
            put(sprite[0], sprite[1], 0x02u);                               // ST
            put(sprite[4] | sprite[5] << 16, 0x00FFF000u, 0x05u);            // XYZ2
            put(sprite[2], sprite[3], 0x02u);
            put(sprite[6] | sprite[7] << 16, 0x00FFF000u, 0x05u);
        }
        put(0x60000000u, 0, 0);                                             // ret
        return p;
    }

    // The status panel for one frame. The clock hand matrices of the panel model (model, at 0xD0 and 0x190 in its node table) turn
    // with the hour (pi per 6, kept between -6 and 5) and the seconds into the hour (pi per 1800, kept between -1800 and 1799), the
    // first one lowered by 0.01. The digit glyph quads in the panel packet (panelPacket) are set from the glyph tables at 0x1AF610 (two floats
    // a digit, 10 blank): the month (the city's monthCount mod 12, plus 1), the year (the count over 12, plus 1, with the frame words
    // beside it moved 0xC0 outward or inward by the digits), the four digit population (the map's population), and the signed three digit
    // approval (the colour word by its size, 50 and 100 the limits, and a minus sign when negative). The alert (alert) is the city
    // flag 4; the detail view (detail) is on in the city mode 2. With the detail view on, the timer (infoFrames, 960 long) shows the stage
    // target text for 480 frames and then the goal's remainder and the mission progress text, and the two money lines go into the other
    // text boxes. The marks shown (markCount) are the count of the city's stamina object times 20 over two million.
    void StatusPanel_Update(GuestPtr<StatusPanel> panel, GuestPtr<CityScene> city)
    {
        struct Locals
        {
            uint8_t gap_00[0x60];
            uint8_t digits[0x10];      // +0x60 a number's digits (mm_Text_SplitDigits)
            char text[0x100];          // +0x70 the line made for the detail text boxes
            char money[0x20];          // +0x170 an amount (mm_Text_FormatMoney)
        };
        static_assert(offsetof(Locals, digits) == 0x60 && offsetof(Locals, text) == 0x70 && offsetof(Locals, money) == 0x170 &&
                      sizeof(Locals) == 0x190);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<uint8_t> digits = frame.at(&Locals::digits);
        const uint32_t p = panel.address, c = city.address;
        const auto word = [](uint32_t at) { return port::load<uint32_t>(at); };
        panel->detail = CityScene_GetMode(city) == 2 ? 1 : 0;
        panel->alert = (city->flags & city_flag::kPopular) != 0u ? 1 : 0;
        const int32_t seconds = city->clock;
        int32_t hour = (seconds / 3600) % 12;
        int32_t minuteSeconds = seconds % 3600;
        if (!(hour + 6 < 12))
            hour -= 12;
        if (!(minuteSeconds + 0x708 < 0xE10))
            minuteSeconds -= 0xE10;
        const GuestPtr<A3DNode> hourHand = modelNode(panel->model, 1), minuteHand = modelNode(panel->model, 2);
        const ps2f pi = ps2f(3.1415927f);
        sdk::sceVu0RotMatrixZ(GuestPtr<Vec4>::of(hourHand->local[0]).address, globals::kIdentityMatrix,
                              (pi * ps2f(static_cast<float>(hour))) / ps2f(6.0f));
        sdk::sceVu0RotMatrixZ(GuestPtr<Vec4>::of(minuteHand->local[0]).address, globals::kIdentityMatrix,
                              (pi * ps2f(static_cast<float>(minuteSeconds))) / ps2f(1800.0f));
        hourHand->local[3].z = -0.01f; // -0.01, over the minute hand
        const uint32_t quads = panel->panelPacket;
        // The two glyph floats of `digit` go to the quad words at `at` and at + 0x20.
        const auto glyph = [&](uint32_t at, int digit) {
            port::store<uint32_t>(quads + at, word(globals::kStatusPanelGlyphs + 4u * static_cast<uint32_t>(digit)));
            port::store<uint32_t>(quads + at + 0x20u, word(globals::kStatusPanelGlyphs + 4u + 4u * static_cast<uint32_t>(digit)));
        };
        const auto blank = [&](uint32_t at) {
            port::store<uint32_t>(quads + at, word(globals::kStatusPanelGlyphs + 0x28u));
            port::store<uint32_t>(quads + at + 0x20u, word(globals::kStatusPanelGlyphs + 0x2Cu));
        };
        // Two table words as one place word: the first plus `offset`, the second in the high half.
        const auto place = [&](uint32_t at, uint32_t low, uint32_t high, uint32_t offset) {
            port::store<uint32_t>(quads + at, (word(low) + offset) | (word(high) << 16));
        };
        const auto digitAt = [&](uint32_t index) { return static_cast<int>(static_cast<int8_t>(frame->digits[index])); };
        const int32_t month = city->monthCount % 12 + 1;
        Text_SplitDigits(digits, month, 2);
        if (!(month < 10))
        {
            glyph(0xD0u, digitAt(0));
            glyph(0x110u, digitAt(1));
        }
        else
        {
            glyph(0xD0u, digitAt(1));
            blank(0x110u);
        }
        const int32_t year = city->monthCount / 12 + 1;
        Text_SplitDigits(digits, year, 2);
        if (!(year < 10))
        {
            glyph(0x1D0u, digitAt(0));
            glyph(0x210u, digitAt(1));
            place(0x260u, globals::kStatusPanelSprites + 0x110u, globals::kStatusPanelSprites + 0x114u, 0xC0u);
            place(0x280u, globals::kStatusPanelSprites + 0x118u, globals::kStatusPanelSprites + 0x11Cu, 0xC0u);
        }
        else
        {
            glyph(0x1D0u, digitAt(1));
            blank(0x210u);
            place(0x260u, globals::kStatusPanelSprites + 0x110u, globals::kStatusPanelSprites + 0x114u, 0u - 0xC0u);
            place(0x280u, globals::kStatusPanelSprites + 0x118u, globals::kStatusPanelSprites + 0x11Cu, 0u - 0xC0u);
        }
        if ((city->flags & city_flag::kHolidayMonth) == 0u)
        {
            port::store<uint32_t>(quads + 0x250u, 0x3F100000u);
            port::store<uint32_t>(quads + 0x270u, 0x3F280000u);
        }
        else
        {
            port::store<uint32_t>(quads + 0x250u, 0x3F280000u);
            port::store<uint32_t>(quads + 0x270u, 0x3F400000u);
        }
        Text_SplitDigits(digits, city->map->population, 4);
        glyph(0x2D0u, digitAt(0));
        glyph(0x310u, digitAt(1));
        glyph(0x350u, digitAt(2));
        glyph(0x390u, digitAt(3));
        if (digitAt(0) == 10)
        {
            place(0x2A0u, globals::kStatusPanelSprites + 0x150u, globals::kStatusPanelSprites + 0x154u, 0u);
            place(0x2C0u, globals::kStatusPanelSprites + 0x158u, globals::kStatusPanelSprites + 0x15Cu, 0u);
        }
        else
        {
            place(0x2A0u, globals::kStatusPanelSprites + 0x130u, globals::kStatusPanelSprites + 0x134u, 0u);
            place(0x2C0u, globals::kStatusPanelSprites + 0x138u, globals::kStatusPanelSprites + 0x13Cu, 0u);
        }
        const int32_t balance = city->approval;
        Text_SplitDigits(digits, std::abs(balance), 3);
        if (balance < 0)
        {
            port::store<uint32_t>(quads + 0x410u, 0x80B48C00u);
            port::store<uint32_t>(quads + 0x420u, 0x3F700000u);
            port::store<uint32_t>(quads + 0x440u, 0x3F800000u);
            frame->digits[0] = 0;
        }
        else
        {
            port::store<uint32_t>(quads + 0x410u, balance < 0x32 ? 0x80808058u : (balance < 0x64 ? 0x80808080u : 0x808080C0u));
            glyph(0x420u, digitAt(0));
        }
        glyph(0x460u, digitAt(1));
        glyph(0x4A0u, digitAt(2));
        if (panel->detail != 0)
        {
            panel->infoFrames = panel->infoFrames + 1;
            if (!(static_cast<uint32_t>(panel->infoFrames) < 0x3C0u))
                panel->infoFrames = 0;
            const uint32_t text = frame.at(&Locals::text).address, money = frame.at(&Locals::money).address;
            if (static_cast<uint32_t>(panel->infoFrames) < 0x1E0u)
                Stage_FormatTargetText(static_cast<int>(c), GuestPtr<char>{text});
            else
            {
                sdk::strcpy(text, globals::kStatusTextHeading);
                const int32_t goal = globals::stageState()->quota;
                const int32_t count = city->map->population;
                if (count < goal)
                    sdk::sprintf(text + static_cast<uint32_t>(sdk::strlen(text)), globals::kStatusTextPeopleNeeded, goal - count);
                else
                    sdk::strcat(text, globals::kStatusTextReached);
                const int32_t level = globals::stageState()->missionKind;
                if (level != 0)
                {
                    const uint32_t end = static_cast<uint32_t>(sdk::strlen(text));
                    const int progress = CityScene_MissionProgress(city);
                    sdk::sprintf(text + end, globals::kStatusTextThemeShare, progress,
                                 port::load<uint32_t>(globals::kThemeNames + 4u * static_cast<uint32_t>(level)));
                }
            }
            TextBox_SetText(panel->text[0], GuestPtr<char>{text}, 0);
            Text_FormatMoney(GuestPtr<char>{money}, globals::stageState()->salary * 2, 0x12, 0);
            sdk::sprintf(text, globals::kStatusTextSalary, money);
            TextBox_SetText(panel->text[2], GuestPtr<char>{text}, 0);
            Text_FormatMoney(GuestPtr<char>{money}, globals::stageState()->money, 0x13, 0);
            sdk::sprintf(text, globals::kStatusTextMoney, money);
            TextBox_SetText(panel->text[1], GuestPtr<char>{text}, 0);
        }
        const int32_t marks = city->stamina->value;
        const int32_t scaled = static_cast<int32_t>(static_cast<uint32_t>(marks) * 20u);
        panel->markCount = scaled / 2000000;
    }

    GuestPtr<StatusPanel> StatusPanel_dtor(GuestPtr<StatusPanel> panel, int16_t deleteFlag)
    {
        if (panel)
        {
            for (uint32_t offset = 0xACu; offset >= 0xA0u; offset -= 4u)
                lifetime::deleteTextBox(panel.address + offset);
            BaseObject_dtor(static_cast<int>(panel.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(panel.address);
        }
        return panel;
    }

    // ---- the city cursor

    namespace
    {
        // CityCursor.mode
        enum : int32_t
        {
            kPointing = 0,
            kListing = 1,       // the buildings stacked on the tile
            kListScrollsUp = 2,
            kListScrollsDown = 3,
            kTearsDown = 4,     // the expulsion order's building
        };
    }

    // The city cursor: the base object, a model loaded (0x1B5EF0) and deleted again at once, the lines and the fade
    // counters cleared, and for each of the two views (0xD0 bytes, one per frame parity) five text boxes (15 by 1,
    // style -1, lines) with five frames (lineFrames, a 24 by 12 box), the info frame (style 0x32) and the fade frame
    // (0x1E), then the view's opening sprite (SpritePacket): a 128 by 64 texture of 8-bit colours (the sizes as log2 in
    // TEX0), corners in 12.4 fixed point from (0x6C00, 0x7900) to (0x9400, 0x8000) until mm_CityCursor_Update opens it
    // out.
    GuestPtr<CityCursor> CityCursor_ctor(GuestPtr<CityCursor> cursor)
    {
        port::GuestFrame<0x60> frame;
        const uint32_t k = cursor.address;
        BaseObject_ctor(static_cast<int>(k));
        uint32_t model = sdk::operator_new(0x60u);
        if (model != 0u)
            model = A3DObject_Load(GuestPtr<A3DObject>{model}, static_cast<int>(globals::kPathDestructA3d), 1).address;
        A3DObject_dtor(GuestPtr<A3DObject>{model}, 1);
        cursor->lineCount = 0;
        cursor->mode = 0;
        const auto newFrame = [](int style, int x, int y) {
            uint32_t object = sdk::operator_new(0xC0u);
            if (object != 0u)
                object = Frame_ctor(GuestPtr<Frame>{object}, style, x, y, 0x18, 0xC, 0xFFF00000u).address;
            return object;
        };
        for (int32_t parity = 0; parity < 2; ++parity)
        {
            const GuestPtr<CityCursorView> view = GuestPtr<CityCursorView>::of(cursor->views[parity]);
            for (int32_t i = 0; i < 5; ++i)
            {
                uint32_t text = sdk::operator_new(0x40u);
                if (text != 0u)
                    text = TextBox_Init(GuestPtr<TextBox>{text}, 0xF, 1, -1).address;
                view->lines[i] = GuestPtr<TextBox>{text};
                view->lineFrames[i] = GuestPtr<Frame>{newFrame(0, 0, 0)};
            }
            view->frame = GuestPtr<Frame>{newFrame(0x32, 0x64, 0x64)};
            view->fadeFrame = GuestPtr<Frame>{newFrame(0x1E, 0x64, 0x64)};
            SpritePacket &sprite = view->sprite;
            packet::putWords(sprite.dmaTag, {packet::kCnt | 8u, 0u});
            packet::putWords(sprite.vifCodes, {0x11000000u, 0x50000008u});         // FLUSH, DIRECT 8
            packet::putWords(sprite.gifTag, {0x8007u, 0x10000000u, 0xEu, 0u});     // 7 loops (EOP) of A+D
            packet::putAd(sprite.rgbaq, 0x80808080u, 0x3F800000u, packet::kGsRgbaq);
            const uint32_t width = static_cast<uint32_t>(Math_Log2(0x80)), height = static_cast<uint32_t>(Math_Log2(0x40));
            packet::putAd(sprite.tex0,
                          packet::packTex0({.tbp0 = 0x3E8Au, .tbw = 2u, .psm = packet::kPsmT8, .tw = width, .th = height, .tcc = 1u,
                                            .tfx = 0u, .cbp = 0x3EAAu, .cpsm = packet::kPsmCt32, .csm = 0u, .csa = 0u, .cld = 1u}),
                          packet::kGsTex0_1);
            packet::putAd(sprite.prim, 0x16u, 0u, packet::kGsPrim);
            packet::putSt(sprite.stA, 0.0f, 0.0f);
            packet::putXyz(sprite.xyzA, 0x79006C00u, 0x0FFF0000u, packet::kGsXyzf2);
            packet::putSt(sprite.stB, 1.0f, 1.0f);
            packet::putXyz(sprite.xyzB, 0x80009400u, 0x0FFF0000u, packet::kGsXyzf2);
            packet::putWords(sprite.ret, {packet::kRet, 0u, 0u, 0u});
        }
        return cursor;
    }

    // The cursor's info window for this frame: its packet and info lines, then either the opening sprite (SpritePacket)
    // over a cleared Z (mode 4) or a dimmed screen with the fade frame (other non-zero modes).
    void CityCursor_Draw(GuestPtr<CityCursor> cursor)
    {
        if (cursor->visible == 0)
            return;
        const uint32_t parity = globals::frameParity.get() & 1u;
        const GuestPtr<CityCursorView> view = GuestPtr<CityCursorView>::of(cursor->views[parity]);
        Dma_AppendCall(static_cast<int>(view->frame.address));
        // lineCount is not checked against 5, so the lines are read as guest addresses like the original.
        const GuestPtr<uint32_t> lines{view.address}, lineFrames = view.field(&CityCursorView::lineFrames).as<uint32_t>();
        for (int i = 0; i < cursor->lineCount; ++i)
        {
            TextBox_Draw(GuestPtr<TextBox>{lines[i]});
            Dma_AppendCall(static_cast<int>(lineFrames[i]));
        }
        if (cursor->mode == kTearsDown)
        {
            DmaList_QueueClearZ();
            Dma_AppendCall(static_cast<int>(view.field(&CityCursorView::sprite).address));
        }
        else if (cursor->mode != kPointing)
        {
            DmaList_QueueFade(0x40, 0);
            const int top = cursor->frameY - cursor->frameStep * 16;
            Frame_SetCorners(view->fadeFrame, cursor->frameX, top, cursor->frameX + 0x180, top + 0xC0);
            Dma_AppendCall(static_cast<int>(view->fadeFrame.address));
        }
    }

    // Places the info window next to the projected cursor point (GS units, 4 fraction bits): x kept within
    // 0x7080..0x9140, the lines stacked upwards from 24 pixels above it, or from 12 pixels below it when they
    // would run off the top (y 0x7A60 at least), and kept above y 0x8700 at the bottom. The fade frame goes 0x6C0
    // to the left, each line's frame behind its text, and the window frame from the point 0x180 to the left.
    void CityCursor_LayoutInfo(GuestPtr<CityCursor> cursor, GuestPtr<Vec4> point, GuestPtr<Vec4> matrix)
    {
        port::GuestLocal<Vec4> screen;
        const uint32_t sx = screen.ptr().address, sy = sx + 4u;
        Math_ProjectPoint(static_cast<int>(cursor.address), screen, point, matrix);
        int x = port::load<int32_t>(sx);
        x = x < 0x7080 ? 0x7080 : x > 0x9140 ? 0x9140 : x;
        port::store<int32_t>(sx, x);
        const int column = (x & 0xFFF0);
        cursor->frameX = column - 0x6C0;
        const int pixelY = port::load<int32_t>(sy) / 16;
        cursor->frameY = (pixelY - 24) * 16;
        int windowTop = pixelY - 12;
        int lineY = pixelY - 24;
        const int lines = cursor->lineCount;
        if (windowTop - lines * 12 < 0x7A6)
        {
            if (windowTop < 0x7A6)
                port::store<int32_t>(sy, 0x7A60);
            const int below = port::load<int32_t>(sy) / 16;
            windowTop = below + 12;
            lineY = below + lines * 12;
            cursor->frameY = lineY * 16;
        }
        else if (windowTop >= 0x865)
        {
            port::store<int32_t>(sy, 0x8700);
            windowTop = 0x864;
            lineY = 0x864 - lines * 12;
            cursor->frameY = lineY * 16;
        }
        const uint32_t parity = globals::frameParity.get() & 1u;
        const GuestPtr<CityCursorView> view = GuestPtr<CityCursorView>::of(cursor->views[parity]);
        // As in CityCursor_Draw, lineCount is not checked against 5.
        const GuestPtr<uint32_t> lineText{view.address}, lineFrames = view.field(&CityCursorView::lineFrames).as<uint32_t>();
        int y = lineY << 4;
        for (int i = 0; i < cursor->lineCount; ++i)
        {
            TextBox_SetPos(GuestPtr<TextBox>{lineText[i]}, column - 0x400, y, -0x100000);
            Frame_SetCorners(GuestPtr<Frame>{lineFrames[i]}, column - 0x580, y, column - 0x400, y + 0xC0);
            y -= 0xC0;
        }
        x = port::load<int32_t>(sx);
        Frame_SetCorners(view->frame, x - 0x180, windowTop << 4, x, port::load<int32_t>(sy));
    }

    void CityCursor_SetTarget(GuestPtr<CityCursor> cursor, uint16_t target, int isPerson, GuestPtr<Vec4> position)
    {
        cursor->targetIsPerson = isPerson;
        cursor->target = target;
        cursor->targetPos = *position;
    }

    namespace
    {
        // A box on the screen in GS window units (1/16 pixel).
        struct ScreenBox
        {
            int32_t x0, y0, x1, y1;
        };

        // A picked building's opening box: about the first corner of the cursor view's frame (mm_Frame_GetRect), 100
        // units across and 25 down for each step of the open timer run so far (30 less the timer, 15 at most) to every
        // side; a side with an end outside 0..0xFFFF is cleared. The view's sprite takes the corners (xyzA left and
        // top, xyzB right and bottom).
        void openPickBox(GuestPtr<CityCursor> cursor, GuestPtr<CityCursorView> view, GuestPtr<ScreenBox> box)
        {
            Frame_GetRect(view->frame, box.field(&ScreenBox::x0).as<uint32_t>(), box.field(&ScreenBox::y0).as<uint32_t>(),
                          box.field(&ScreenBox::x1).as<uint32_t>(), box.field(&ScreenBox::y1).as<uint32_t>());
            int32_t steps = 30 - cursor->openTimer;
            if (steps >= 16)
                steps = 15;
            const int32_t down = 25 * steps, across = 4 * down;
            const int32_t x = box->x0, y = box->y0;
            *box = ScreenBox{x - across, y - down, x + across, y + down};
            const auto outside = [](int32_t a, int32_t b) { return a < 0 || b < 0 || a >= 0x10000 || b >= 0x10000; };
            if (outside(box->x0, box->x1))
            {
                box->x1 = 0;
                box->x0 = 0;
            }
            if (outside(box->y0, box->y1))
            {
                box->y1 = 0;
                box->y0 = 0;
            }
            view->sprite.xyzA.xy = static_cast<uint32_t>(box->x0) | (static_cast<uint32_t>(box->y0) << 16);
            view->sprite.xyzB.xy = static_cast<uint32_t>(box->x1) | (static_cast<uint32_t>(box->y1) << 16);
        }
    }

    // Picking a building: one marked by an event (flag 0x200) queues event 0x106; otherwise the building menu opens
    // (mode 0xA) for it, the cursor in mode 4 with its open timer at 30, and this frame's view gets its opening box
    // (openPickBox).
    void CityCursor_SelectTile(GuestPtr<CityCursor> cursor, int object, GuestPtr<CityScene> city)
    {
        if ((Map_GetRecord(city->map, object)->flags & object_flag::kInEvent) != 0)
        {
            Event_Trigger(city->events, 0x106, city, GuestPtr<MapPerson>{0});
            return;
        }
        cursor->picked = object;
        CityScene_PushMode(city, city_mode::kBuildingList);
        cursor->mode = 4;
        cursor->openTimer = 30;
        struct Locals
        {
            uint8_t gap_00[0x4C];
            ScreenBox box;             // +0x4C
            uint8_t gap_5C[4];
        };
        static_assert(offsetof(Locals, box) == 0x4C && sizeof(Locals) == 0x60);
        port::GuestFrameOf<Locals> frame;
        const GuestPtr<CityCursorView> view = cursor.field(&CityCursor::views) + static_cast<int32_t>(globals::frameParity.get() & 1u);
        openPickBox(cursor, view, frame.at(&Locals::box));
    }

    // The Cross button on the thing under the cursor (target; 0xFFFF for nothing), when the city is in mode 1 and the Square-side
    // button 0x20 is not held. A cursor on a building (targetIsPerson 0) either picks the tile (the player is in mode 3) or
    // starts a talk about the object (mode view 1), or asks for mode 0xA with its marks reset; with a person view, unless the
    // player is in mode 3, a talk starts about the building at the person's tile (x and z on the 128-tile map, from the map's
    // person record).
    void CityCursor_Move(GuestPtr<CityCursor> cursor, GuestPtr<CityScene> city, int enabled)
    {
        if (cursor->target == 0xFFFFu || enabled == 0)
            return;
        if (CityScene_GetMode(city) != 1)
            return;
        if ((Pad_Pressed(0) & pad::kCross) == 0)
            return;
        if ((Pad_Held(0) & pad::kCircle) != 0)
            return;
        const auto player = [&] { return city->player; };
        if (cursor->targetIsPerson == 0)
        {
            if (cursor->lineCount != 1)
            {
                CityScene_PushMode(city, city_mode::kBuildingList);
                cursor->mode = 1;
                cursor->frameStep = 0;
                cursor->openTimer = 0;
            }
            else if (Player_GetMode(player()) == 3)
                CityCursor_SelectTile(cursor, cursor->target, city);
            else
                CityScene_StartTalk(city, 0, cursor->target, 0x1770, 0);
            return;
        }
        if (Player_GetMode(player()) == 3)
            return;
        const GuestPtr<CityMap> map{city->map.address};
        const uint32_t person = cursor->target;
        const uint32_t record = (map->people + static_cast<int32_t>(person)).address;
        const int x = sdk::fptosi(ps2f(64.0f) + ps2f(std::bit_cast<float>(port::load<uint32_t>(record))));
        const int z = sdk::fptosi(ps2f(64.0f) - ps2f(std::bit_cast<float>(port::load<uint32_t>(record + 8u))));
        const GuestPtr<MapObject> object = Map_FindPersonObjectOnTile(map, person, static_cast<uint16_t>(x + (z << 7)));
        CityScene_StartTalk(city, 0, object->id, cursor->target, 0);
    }

    // The info window of the city cursor: the view for this frame's parity (0x1BDCD0 & 1) has its five line frames
    // reset to style 0 and the lines refilled from what the cursor points at (target, 0xFFFF for nothing; a building
    // when targetIsPerson is 0, otherwise a person). A building lists the families of all the objects on its tile,
    // starting with the pointed one (the chain of the objects' nextOnTile, ended by 0x3F80): the family name (a family
    // not in the cache gets the text at 0x1B5ED8) and a frame style 9 plus the best friendship band of its members. A
    // person gives one line, "name" over "phone" from the formats at 0x1B5EE0, with the frame style of its band. The
    // window's own frame is style 0x32 with no line, 0x35 when the player is in mode 3, else 0x34. The anchor is the
    // pointed place (a building's centre, a person's feet) with its height from the terrain, 0.6 above it for anything
    // pointed at (heights grow downwards), and the window is laid out next to its projection
    // (mm_CityCursor_LayoutInfo).
    void CityCursor_UpdateInfo(GuestPtr<CityCursor> cursor, GuestPtr<CityScene> city)
    {
        port::GuestFrame<0xF0> frame;
        const uint32_t sp = frame.ptr().address;
        const uint32_t point = sp + 0xC0u, text = sp + 0xD0u;
        const uint32_t matrix = city->cityCamera.field(&CityCamera::base).field(&Camera::worldScreenA).address;
        const GuestPtr<Vec4> place{point};
        *place = cursor->targetPos;
        ps2f lift(0.0f);
        // The view of this frame's parity; its lines are indexed by guest address, any count, as the original does.
        const GuestPtr<CityCursorView> view = GuestPtr<CityCursorView>::of(cursor->views[globals::frameParity.get() & 1u]);
        const auto lineBox = [&](int32_t index) { return (GuestPtr<GuestPtr<TextBox>>::of(view->lines[0]) + index)[0]; };
        const auto lineFrame = [&](int32_t index) { return (GuestPtr<GuestPtr<Frame>>::of(view->lineFrames[0]) + index)[0]; };
        const auto count = [&]() { return cursor->lineCount; };
        for (int i = 0; i < 5; ++i)
            Frame_SetStyle(lineFrame(i), 0);
        cursor->lineCount = 0;
        const uint32_t target = cursor->target;
        if (target != 0xFFFFu)
        {
            if (cursor->targetIsPerson == 0)
            {
                const GuestPtr<MapObject> object = Map_GetRecord(city->map, static_cast<int>(target));
                const ps2f half = fromInt(typeOf(object)->size) / ps2f(2.0f);
                place->x = (fromInt(xOf(object->tile)) - ps2f(64.0f)) + half;
                place->z = (fromInt(0x80 - zOf(object->tile)) - ps2f(64.0f)) - half;
                lift = ps2f(0.6f);
                uint32_t next = GuestPtr<uint16_t>::of(cursor->target).address; // then each object's next on the tile
                while (port::load<uint16_t>(next) != kNoObject)
                {
                    const GuestPtr<MapObject> here = Map_GetRecord(city->map, static_cast<int>(port::load<uint16_t>(next)));
                    const uint32_t record = static_cast<uint32_t>(Family_Prefetch(here->family, 1));
                    if (record == 0u)
                        TextBox_SetText(lineBox(count()), GuestPtr<char>{globals::kCursorEmptyText}, 1);
                    else
                    {
                        TextBox_SetText(lineBox(count()), GuestPtr<char>{record}, 1);
                        const uint32_t family = here->family;
                        int band = 0;
                        const uint32_t members = static_cast<uint32_t>(Family_Prefetch(static_cast<int>(family), 1));
                        if (members != 0u)
                            for (int member = 0; member < GuestPtr<Family>{members}->memberCount; ++member)
                            {
                                const int found = Family_GetFriendshipBand(static_cast<int>(family), member);
                                if (band < found)
                                    band = found;
                            }
                        if (band != 0)
                            Frame_SetStyle(lineFrame(count()), band + 9);
                    }
                    cursor->lineCount = count() + 1;
                    next = here.field(&MapObject::nextOnTile).address;
                }
            }
            else
            {
                lift = ps2f(0.6f);
                const GuestPtr<MapPerson> who = city->map->people + static_cast<int>(target);
                const uint32_t record = static_cast<uint32_t>(Family_Prefetch(who->family, 1));
                if (record == 0u)
                    TextBox_SetText(lineBox(0), GuestPtr<char>{globals::kCursorEmptyText}, 1);
                else
                {
                    place->x = who->x;
                    place->z = who->z;
                    const uint32_t member = record + 0x48u * who->member;
                    sdk::sprintf(text, globals::kCursorTextName, member + 0x5Cu, member + 0x4Cu);
                    TextBox_SetText(lineBox(count()), GuestPtr<char>{text}, 1);
                    const int band = Family_GetFriendshipBand(who->family, who->member);
                    if (band != 0)
                        Frame_SetStyle(lineFrame(count()), band + 9);
                    cursor->lineCount = count() + 1;
                }
            }
        }
        const GuestPtr<Frame> windowFrame = view->frame;
        if (count() == 0)
            Frame_SetStyle(windowFrame, 0x32);
        else if (Player_GetMode(city->player) == 3)
            Frame_SetStyle(windowFrame, 0x35);
        else
            Frame_SetStyle(windowFrame, 0x34);
        place->y = Map_SampleHeight(city->map, place->x, place->z) - lift;
        place->w = 1.0f;
        CityCursor_LayoutInfo(cursor, GuestPtr<Vec4>{point}, GuestPtr<Vec4>{matrix});
    }

    // The city cursor's info window for one frame (nothing while visible is clear). The info text is refreshed
    // (CityCursor_UpdateInfo), then by the mode: 0 moves the cursor (CityCursor_Move, with the enabled flag); 1 is the
    // info list: Cross (with Circle not held) takes the entry the frame step (frameStep) is on (twelve to a line, six
    // to an entry: the entries are the chain of ids from target, each record's next in nextOnTile, ending at 0x3F80),
    // picking the tile in the placing mode (3) and starting a talk otherwise; Triangle closes it (mode 0, the city mode
    // popped); up (when there is a line above) and down (when the step is above 0) start the step scrolling (modes 2
    // and 3, sound 0). 2 and 3 move the step by one a frame (up, down) for twelve frames (openTimer), then back to 1. 4
    // clears the picked building: this frame's view's sprite (SpritePacket) opens out around the info frame's position
    // as the timer runs down (25 by 100 units a step, at most 15 steps, kept in the 16 bit range), and when the timer
    // (30 at the pick) runs out the picked building is plotted on the minimap, its family removed from the applicants,
    // the approval lowered by 20, the tile area turned to rubble and the mode popped (twice if the city is then in mode
    // 10); the cursor goes back to mode 0.
    void CityCursor_Update(GuestPtr<CityCursor> cursor, GuestPtr<CityScene> city, int enabled)
    {
        struct Locals
        {
            uint8_t gap_00[0x70];
            ScreenBox box;             // +0x70
        };
        static_assert(offsetof(Locals, box) == 0x70 && sizeof(Locals) == 0x80);
        port::GuestFrameOf<Locals> frame;
        const uint32_t c = city.address;
        if (cursor->visible == 0)
            return;
        const uint32_t parity = globals::frameParity.get() & 1u;
        CityCursor_UpdateInfo(cursor, city);
        const auto map = [city]() { return city->map; };
        switch (cursor->mode)
        {
        case kPointing:
            CityCursor_Move(cursor, city, enabled);
            return;
        case kListing:
        {
            if ((Pad_Pressed(0) & pad::kCross) != 0u && (Pad_Held(0) & pad::kCircle) == 0u)
            {
                Sound_PlaySe(se::kDecide, 0, 0x3C, 0.0f, 0.0f);
                const int32_t wanted = cursor->frameStep / 6;
                int32_t index = 0;
                uint32_t at = cursor.field(&CityCursor::target).address;
                for (;;)
                {
                    const uint32_t id = port::load<uint16_t>(at);
                    if (id == kNoObject)
                        return;
                    if (index == wanted)
                    {
                        if (Player_GetMode(city->player) == player_mode::kExpulsionOrder)
                            CityCursor_SelectTile(cursor, static_cast<int>(id), city);
                        else
                            CityScene_StartTalk(city, 0, static_cast<int>(id), kNoPerson, talk_origin::kCursor);
                        return;
                    }
                    at = Map_GetRecord(map(), static_cast<int>(id)).field(&MapObject::nextOnTile).address;
                    ++index;
                }
            }
            if ((Pad_Pressed(0) & pad::kTriangle) != 0u)
            {
                Sound_PlaySe(se::kCancel, 0, 0x3C, 0.0f, 0.0f);
                cursor->mode = kPointing;
                CityScene_PopMode(city);
                return;
            }
            if ((Pad_Held(0) & pad::kUp) != 0u)
            {
                if (cursor->frameStep < (cursor->lineCount - 1) * 12)
                {
                    Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
                    cursor->mode = kListScrollsUp;
                }
                return;
            }
            if ((Pad_Held(0) & pad::kDown) != 0u && cursor->frameStep > 0)
            {
                Sound_PlaySe(se::kMove, 0, 0x3C, 0.0f, 0.0f);
                cursor->mode = kListScrollsDown;
            }
            return;
        }
        case kListScrollsUp:
        case kListScrollsDown:
        {
            cursor->frameStep = cursor->frameStep + (cursor->mode == kListScrollsUp ? 1 : -1);
            const int32_t timer = cursor->openTimer + 1;
            cursor->openTimer = timer;
            if (timer == 12)
            {
                cursor->mode = kListing;
                cursor->openTimer = 0;
            }
            return;
        }
        case kTearsDown:
        {
            openPickBox(cursor, GuestPtr<CityCursorView>::of(cursor->views[parity]), frame.at(&Locals::box));
            const int32_t left = cursor->openTimer - 1;
            cursor->openTimer = left;
            if (left != 0)
                return;
            const int32_t picked = cursor->picked;
            const GuestPtr<MapObject> record = Map_GetRecord(map(), picked);
            const GuestPtr<BuildingType> type = typeOf(record);
            if ((type->flags & type_flag::kField) == 0u)
                Sound_PlaySe(se::kTearDown, 0, 0x3C, 0.0f, 0.0f);
            Minimap_Plot(city->minimap, record->tile, type->size, 4, 0);
            const uint32_t tile = record->tile;
            const int size = type->size;
            CityScene_AddApproval(city, -20);
            Applicants_RemoveFamily(city->applicants, record->family);
            port::callGuest<void>(map()->vtable->clearObject, map(), picked);
            Map_PlaceRubbleArea(map(), static_cast<int>(tile & 0x7Fu), static_cast<int>(tile >> 7), size, GuestPtr<CityScene>{c});
            CityScene_PopMode(city);
            if (CityScene_GetMode(city) == city_mode::kBuildingList)
                CityScene_PopMode(city);
            cursor->mode = kPointing;
            return;
        }
        default:
            return;
        }
    }

    // Two views of 0xD0 bytes: the fade and info frames, then five lines each with the frame behind it.
    GuestPtr<CityCursor> CityCursor_dtor(GuestPtr<CityCursor> cursor, int16_t deleteFlag)
    {
        if (cursor)
        {
            for (int32_t parity = 0; parity < 2; ++parity)
            {
                CityCursorView &view = cursor->views[parity];
                lifetime::deleteFrame(port::guest(&view.fadeFrame));
                lifetime::deleteFrame(port::guest(&view.frame));
                for (int32_t line = 0; line < 5; ++line)
                {
                    lifetime::deleteTextBox(port::guest(&view.lines[line]));
                    lifetime::deleteFrame(port::guest(&view.lineFrames[line]));
                }
            }
            BaseObject_dtor(static_cast<int>(cursor.address), 0);
            if (0 < deleteFlag)
                sdk::operator_delete(cursor.address);
        }
        return cursor;
    }

    PORT_FN(Widget_ctor);
    PORT_FN(Widget_Open);
    PORT_FN(Widget_Close);
    PORT_FN(Widget_GetState);
    PORT_FN(Widget_Update);
    PORT_FN(Widget_Idle);
    PORT_FN(Widget_Active);
    PORT_FN(Widget_Draw);
    PORT_FN(Widget_IsActive);
    PORT_FN(Widget_IsIdle);
    PORT_FN(Widget_Step);
    PORT_FN(Widget_Closed);
    PORT_FN(Widget_Closing);
    PORT_FN(Widget_Opened);
    PORT_FN(Widget_Opening);
    PORT_FN(Widget_dtor);
    PORT_FN(Frame_ctor);
    PORT_FN(Frame_SetStyle);
    PORT_FN(Frame_SetRect);
    PORT_FN(Frame_SetCorners);
    PORT_FN(Frame_GetRect);
    PORT_FN(Frame_Draw);
    PORT_FN(Frame_DeletingDtor);
    PORT_FN(TextBox_SetText);
    PORT_FN(TextBox_AppendText);
    PORT_FN(TextBox_Draw);
    PORT_FN(TextBox_Build);
    PORT_FN(TextBox_SetPos);
    PORT_FN(TextBox_SetPosAndSize);
    PORT_FN(TextBox_SetCharSize);
    PORT_FN(TextBox_Init);
    PORT_FN(TextBox_dtor);
    PORT_FN(WaitText_Create);
    PORT_FN(WaitText_Set);
    PORT_FN(WaitText_Draw);
    PORT_FN(WaitText_Append);
    PORT_FN(WaitText_Delete);
    PORT_FN(MsgWin_ctor);
    PORT_FN(MsgWin_Update);
    PORT_FN(MsgWin_Draw);
    PORT_FN(MsgWin_NextLine);
    PORT_FN(MsgWin_SetMessage);
    PORT_FN(MsgWin_TypeNext);
    PORT_FN(MsgWin_Closing);
    PORT_FN(MsgWin_Opening);
    PORT_FN(MsgWin_dtor);
    PORT_FN(ListMenu_ctor);
    PORT_FN(ListMenu_ScrollTo);
    PORT_FN(ListMenu_Place);
    PORT_FN(ListMenu_SetItemText);
    PORT_FN(ListMenu_Draw);
    PORT_FN(ListMenu_ClearItem);
    PORT_FN(ListMenu_HandleInput);
    PORT_FN(ListMenu_AddItems);
    PORT_FN(ListMenu_dtor);
    PORT_FN(MenuWin_ctor);
    PORT_FN(MenuWin_Draw);
    PORT_FN(MenuWin_Closing);
    PORT_FN(MenuWin_Open);
    PORT_FN(MenuWin_FillItems);
    PORT_FN(MenuWin_Opening);
    PORT_FN(MenuWin_Update);
    PORT_FN(MenuWin_dtor);
    PORT_FN(Notice_ctor);
    PORT_FN(Notice_Draw);
    PORT_FN(Notice_Tick);
    PORT_FN(Notice_Clear);
    PORT_FN(Notice_Show);
    PORT_FN(Notice_ShowText);
    PORT_FN(Notice_ShowCentered);
    PORT_FN(Notice_dtor);
    PORT_FN(NameEntry_ctor);
    PORT_FN(NameEntry_Close);
    PORT_FN(NameEntry_Update);
    PORT_FN(NameEntry_Draw);
    PORT_FN(NameEntry_Setup);
    PORT_FN(NameEntry_HandleInput);
    PORT_FN(NameEntry_CreateTexts);
    PORT_FN(NameEntry_dtor);
    PORT_FN(Minimap_ctor);
    PORT_FN(Minimap_Plot);
    PORT_FN(Minimap_SetView);
    PORT_FN(Minimap_BuildPacket);
    PORT_FN(Minimap_Draw);
    PORT_FN(Minimap_DeletingDtor);
    PORT_FN(StatusPanel_ctor);
    PORT_FN(StatusPanel_Draw);
    PORT_FN(StatusPanel_BuildPacket);
    PORT_FN(StatusPanel_Update);
    PORT_FN(StatusPanel_dtor);
    PORT_FN(CityCursor_ctor);
    PORT_FN(CityCursor_Draw);
    PORT_FN(CityCursor_LayoutInfo);
    PORT_FN(CityCursor_SetTarget);
    PORT_FN(CityCursor_SelectTile);
    PORT_FN(CityCursor_Move);
    PORT_FN(CityCursor_UpdateInfo);
    PORT_FN(CityCursor_Update);
    PORT_FN(CityCursor_dtor);
}
