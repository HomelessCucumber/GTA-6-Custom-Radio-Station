--!strict
-- GTA6 Custom Radio - song progress bar on the radio wheel.
-- Needs plugins\gta6-custom-radio.asi. The plugin publishes the song position, the bar's place
-- and color in a small block at one of these fixed addresses; this script only reads it and draws.
-- Bar position, size and color are set in plugins\GTA6-Custom-Radio\radio.ini (bar_x, bar_y, ...).

local ADDRS = { 0x3C6D0000000, 0x5C6D0000000, 0x7C6D0000000, 0x1C6D0000000 }
local MAGIC = "G6CRHUD1"
local SIZE = 56

local block: number? = nil
local retry = 0.0
local last_seq = -1
local stale = 0.0

local hud_frames = 0
local drawn = 0
local status_timer = 0.0

local bar = { show = false, pos = 0.0, len = 0.0, x = 0.0, y = 0.0, w = 0.0, h = 0.0,
              sw = 0, sh = 0, fill = { 1.0, 0.55, 0.0, 1.0 }, back = { 1.0, 1.0, 1.0, 0.25 } }

local function find_block(): number?
    for _, a in ADDRS do
        local b = vise.memory.read(a, 8)
        if b and buffer.tostring(b) == MAGIC then
            return a
        end
    end
    return nil
end

vise.on_tick(function(dt: number)
    status_timer -= dt
    if status_timer <= 0 then
        status_timer = 2.0
        pcall(function()
            vise.storage.set("status", string.format("ui=%s block=%s show=%s len=%.1f screen=%dx%d hud_frames=%d drawn=%d",
                tostring(vise.ui.available()), block and string.format("%X", block) or "none", tostring(bar.show),
                bar.len, bar.sw, bar.sh, hud_frames, drawn))
        end)
    end
    if not block then
        retry -= dt
        if retry > 0 then return end
        retry = 2.0
        block = find_block()
        if not block then return end
        vise.log("gta6-custom-radio-bar: connected to the radio plugin")
    end
    local b = vise.memory.read(block :: number, SIZE)
    if not b then
        block = nil
        bar.show = false
        return
    end
    local seq = buffer.readu32(b, 8)
    if seq == last_seq then
        stale += dt
    else
        stale = 0.0
        last_seq = seq
    end
    bar.show = buffer.readu32(b, 12) ~= 0 and stale < 0.5
    bar.pos = buffer.readf32(b, 16)
    bar.len = buffer.readf32(b, 20)
    bar.x = buffer.readf32(b, 24)
    bar.y = buffer.readf32(b, 28)
    bar.w = buffer.readf32(b, 32)
    bar.h = buffer.readf32(b, 36)
    bar.sw = buffer.readu32(b, 40)
    bar.sh = buffer.readu32(b, 44)
    for i = 1, 4 do
        bar.fill[i] = buffer.readu8(b, 47 + i) / 255
        bar.back[i] = buffer.readu8(b, 51 + i) / 255
    end
end)

local function mmss(t: number): string
    t = math.max(0, math.floor(t))
    return string.format("%d:%02d", t // 60, t % 60)
end

vise.ui.on_hud(function()
    hud_frames += 1
    if not bar.show or bar.len <= 0 or bar.sw <= 0 or bar.sh <= 0 then return end
    local x = bar.x * bar.sw
    local y = bar.y * bar.sh
    local w = bar.w * bar.sw
    local h = math.max(2, bar.h * bar.sh)
    local t = math.clamp(bar.pos / bar.len, 0, 1)
    local f, k = bar.fill, bar.back
    drawn += 1
    vise.ui.draw_rect(x, y, w, h, k[1], k[2], k[3], k[4], h / 2)
    if t > 0 then
        vise.ui.draw_rect(x, y, math.max(h, w * t), h, f[1], f[2], f[3], f[4], h / 2)
    end
    -- Position on the left of the bar, song length on the right.
    local left = mmss(math.min(bar.pos, bar.len))
    local right = mmss(bar.len)
    local lw, lh = vise.ui.measure_text(left)
    local _, rh = vise.ui.measure_text(right)
    local gap = math.max(8, bar.sh * 0.006)
    local cy = y + h / 2
    vise.ui.draw_text(x - gap - lw, cy - lh / 2, left, 1, 1, 1, 0.95)
    vise.ui.draw_text(x + w + gap, cy - rh / 2, right, 1, 1, 1, 0.95)
end)
