-- runs inside real vim (nvim --clean --headless -l -). `cases` is prepended by tools/golden.sh.
-- vim defaults are pinned so the answers do not depend on whose machine made them.
vim.cmd('set cpo&vim sol noai nosi nocin nojs tw=0 ww=b,s ve= sel=inclusive bs=indent,eol,start isk=@,48-57,_,192-255 mps=(:),{:},[:] report=99999 nosm nosmd nosta sts=0 et sw=2 nosr fo= com= nomore notildeop cb= mouse= ws noic noscs magic nohls nois')
-- the room is the window: H M L are the text's top, middle and bottom row. vim's own window shows 22 rows, and a
-- text typed taller than that rolls it. so it is made taller than any text a case can grow to
vim.o.lines = 60
vim.api.nvim_win_set_height(0, 58)
-- messages go to a ui that shows none: vim pauses a second or three after one when the keys are typed
vim.ui_attach(vim.api.nvim_create_namespace('quiet'), { ext_messages = true }, function() end)
pcall(vim.cmd, 'mapclear')
pcall(vim.cmd, 'mapclear!')
-- <F5> stands before typed text: when the command did not start insert mode, the text is thrown away
-- instead of running as commands. in insert mode it does nothing
vim.keymap.set('i', '<F5>', '<Nop>')
vim.keymap.set({ 'n', 'x' }, '<F5>', function() repeat local c = vim.fn.getchar(0) until c == 0 or c == 27 end) -- text always ends in <Esc>
-- the setup before each case, as one :normal, silently.
-- setting undolevels closes the undo block, as typing the next command by hand would
local feed = function(keys)
  vim.cmd('silent! execute "normal ' .. keys:gsub('[\\"<]', '\\%0') .. '"')
  vim.o.undolevels = 1000
end
local left = 0 -- answers that could not be written down
for line in cases:gmatch('[^\n]+') do
  local text, r, c, keys = line:match('^(.-)\t(%d+),(%d+)\t(.+)$')
  if text and line:sub(1, 1) ~= '#' then
    -- no case leans on the one before it: no recording going on, a known last change (x), empty registers,
    -- none played yet (@@ finds an empty one), no undo history
    -- a register whose keys ran out in insert mode still counts as playing until a key is typed, and q does
    -- nothing while one plays: a typed no-op first
    vim.api.nvim_feedkeys(vim.keycode('<Ignore>'), 'xt', false)
    if vim.fn.reg_recording() ~= '' then feed('q') end
    vim.api.nvim_buf_set_lines(0, 0, -1, false, { 'a' })
    vim.api.nvim_win_set_cursor(0, { 1, 0 })
    -- a known :s before: ZXZ was looked for and XZX was to be written, with no flags (& and ~ read them), and :"
    -- was the last line typed (@: types it again). both can end up in the text and be played from a register:
    -- neither may spell ZQ, which quits vim with cases still to ask
    vim.cmd('silent! s/ZXZ/XZX/')
    vim.api.nvim_feedkeys(vim.keycode(':"<CR>'), 'xt', false)
    -- nothing on the replace stack: r leaves what it wrote over there, and only leaving insert mode empties it
    feed('i<Esc>')
    -- ^A writes hex letters in the case of the last letter it cut, in any buffer, ever: lower, as in a new vim
    vim.api.nvim_buf_set_lines(0, 0, -1, false, { '0xa' })
    feed('<C-a>')
    vim.api.nvim_buf_set_lines(0, 0, -1, false, { 'a' })
    feed('x')
    -- and a known last selection for a count before v to take again: one cell, by the letter, on an empty row.
    -- twice: a . that ran a capital command on a selection (vA, VD) leaves a kind behind that the next selection
    -- used takes for its own (v_visop, restore_visual_mode), and the first of these is the one that takes it
    feed('vy')
    feed('vy')
    -- an emptied register still knows whether it last held rows, and a selection replaced from it (vp) breaks
    -- the row in two if it did. so each is first made to hold plain text: empty the way a new vim's are
    for reg in ('"0123456789abcdefghijklmnopqrstuvwxyz-'):gmatch('.') do
      vim.fn.setreg(reg, 'x', 'c')
      vim.fn.setreg(reg, {})
    end
    feed('@z')
    vim.o.undolevels = -1
    vim.api.nvim_buf_set_lines(0, 0, -1, false, vim.split(text, '\\n', { plain = true }))
    vim.cmd('silent! 1t0 | silent! 1d _') -- U has no row to put back: :t and :d forget the one it kept
    vim.o.undolevels = 1000
    vim.api.nvim_win_set_cursor(0, { tonumber(r) + 1, tonumber(c) })
    vim.cmd('delmarks a-zA-Z<>[].^"') -- no marks, no last selection, and '' leads back to where the case began
    vim.cmd('clearjumps') -- and the jump list holds only that
    vim.cmd("normal! m'")
    vim.fn.setcharsearch({ char = '' })
    vim.fn.setreg('/', '') -- no last pattern, and the next n goes forward
    vim.v.searchforward = 1
    -- one command at a time, typed, as a hero types them: q records only typed keys, and a command that fails
    -- drops what a register or a . was about to run, not what was typed after it.
    -- then the cursor goes back on its row, as the main loop puts it before the next key
    for cmd in keys:gmatch('%S+') do
      vim.api.nvim_feedkeys(vim.keycode(cmd), 'xt', false)
      vim.cmd('execute "normal! \\<Ignore>"')
      vim.o.undolevels = 1000
    end
    local cur = vim.api.nvim_win_get_cursor(0)
    local out = table.concat(vim.api.nvim_buf_get_lines(0, 0, -1, false), '\\n')
    -- a selection left open is part of the answer: its kind and where it began. then it is closed, for the next case
    local mode, lit = vim.fn.mode(), ''
    if mode == 'v' or mode == 'V' or mode == '\22' then
      local at = vim.fn.getpos('v')
      lit = ',' .. (mode == '\22' and 'b' or mode) .. ',' .. at[2] - 1 .. ',' .. at[3] - 1
      vim.cmd('silent! execute "normal! \\<Esc>"')
    end
    -- a row that holds a tab, a line feed or a nul cannot be written down here: a line of this file is one case, with
    -- tabs between its parts, and its reader stops at a nul
    if out:find('[%z\t\n]') then left = left + 1
    else io.write(line, '\t', out, '\t', cur[1] - 1, ',', cur[2], lit, '\n') end
  end
end
-- the last line: every case was reached, and this many answers were left out. tools/golden.sh takes it off again
io.write('# left out ', left, '\n')
