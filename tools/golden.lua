-- runs inside real vim (nvim --clean --headless -l -). `cases` is prepended by tools/golden.sh.
-- vim defaults are pinned so the answers do not depend on whose machine made them.
vim.cmd('set cpo&vim sol noai nosi nocin nojs tw=0 ww=b,s ve= sel=inclusive bs=indent,eol,start isk=@,48-57,_,192-255 mps=(:),{:},[:] para= sect= report=99999 nosm nosmd nosta sts=0 fo= com= nomore notildeop cb= mouse= ws noic noscs magic nohls nois')
pcall(vim.cmd, 'mapclear')
pcall(vim.cmd, 'mapclear!')
-- <F5> stands before typed text: when the command did not start insert mode, the text is thrown away
-- instead of running as commands. in insert mode it does nothing
vim.keymap.set('i', '<F5>', '<Nop>')
vim.keymap.set({ 'n', 'x' }, '<F5>', function() repeat local c = vim.fn.getchar(0) until c == 0 or c == 27 end) -- text always ends in <Esc>
-- typed as one :normal, silently: a message on screen makes vim pause a second before the next insert.
-- setting undolevels closes the undo block, as typing the next command by hand would
local feed = function(keys)
  vim.cmd('silent! execute "normal ' .. keys:gsub('[\\"<]', '\\%0') .. '"')
  vim.o.undolevels = 1000
end
for line in cases:gmatch('[^\n]+') do
  local text, r, c, keys = line:match('^(.-)\t(%d+),(%d+)\t(.+)$')
  if text and line:sub(1, 1) ~= '#' then
    -- no case leans on the one before it: a known last change (x), empty registers, no undo history
    vim.api.nvim_buf_set_lines(0, 0, -1, false, { 'a' })
    vim.api.nvim_win_set_cursor(0, { 1, 0 })
    -- nothing on the replace stack: r leaves what it wrote over there, and only leaving insert mode empties it
    feed('i<Esc>')
    feed('x')
    -- and a known last selection for a count before v to take again: one cell, by the letter, on an empty row
    feed('vy')
    -- an emptied register still knows whether it last held rows, and a selection replaced from it (vp) breaks
    -- the row in two if it did. so each is first made to hold plain text: empty the way a new vim's are
    for reg in ('"0123456789abcdefghijklmnopqrstuvwxyz-'):gmatch('.') do
      vim.fn.setreg(reg, 'x', 'c')
      vim.fn.setreg(reg, {})
    end
    vim.o.undolevels = -1
    vim.api.nvim_buf_set_lines(0, 0, -1, false, vim.split(text, '\\n', { plain = true }))
    vim.o.undolevels = 1000
    vim.api.nvim_win_set_cursor(0, { tonumber(r) + 1, tonumber(c) })
    vim.cmd('delmarks a-zA-Z<>[].^"') -- no marks, no last selection, and '' leads back to where the case began
    vim.cmd("normal! m'")
    vim.fn.setcharsearch({ char = '' })
    vim.fn.setreg('/', '') -- no last pattern, and the next n goes forward
    vim.v.searchforward = 1
    -- one command at a time: a command that fails makes vim drop the rest of what was typed ahead
    for cmd in keys:gmatch('%S+') do feed(cmd) end
    local cur = vim.api.nvim_win_get_cursor(0)
    local out = table.concat(vim.api.nvim_buf_get_lines(0, 0, -1, false), '\\n')
    io.write(line, '\t', out, '\t', cur[1] - 1, ',', cur[2])
    -- a selection left open is part of the answer: its kind and where it began. then it is closed, for the next case
    local mode = vim.fn.mode()
    if mode == 'v' or mode == 'V' or mode == '\22' then
      local at = vim.fn.getpos('v')
      io.write(',', mode == '\22' and 'b' or mode, ',', at[2] - 1, ',', at[3] - 1)
      vim.cmd('silent! execute "normal! \\<Esc>"')
    end
    io.write('\n')
  end
end
