-- runs inside real vim (nvim --clean --headless -l -). `cases` is prepended by tools/golden.sh.
-- vim defaults are pinned so the answers do not depend on whose machine made them.
vim.cmd('set cpo&vim sol noai ww=b,s ve= sel=inclusive bs=indent,eol,start isk=@,48-57,_,192-255 mps=(:),{:},[:] para= sect= report=99999')
pcall(vim.cmd, 'mapclear')
pcall(vim.cmd, 'mapclear!')
for line in cases:gmatch('[^\n]+') do
  local text, r, c, keys = line:match('^(.-)\t(%d+),(%d+)\t(.+)$')
  if text and line:sub(1, 1) ~= '#' then
    vim.api.nvim_buf_set_lines(0, 0, -1, false, vim.split(text, '\\n', { plain = true }))
    vim.api.nvim_win_set_cursor(0, { tonumber(r) + 1, tonumber(c) })
    vim.fn.setcharsearch({ char = '' })
    -- one command at a time: a command that fails makes vim drop the rest of what was typed ahead
    for cmd in keys:gmatch('%S+') do
      vim.api.nvim_feedkeys(vim.api.nvim_replace_termcodes(cmd, true, true, true), 'ntx', false)
    end
    local cur = vim.api.nvim_win_get_cursor(0)
    local out = table.concat(vim.api.nvim_buf_get_lines(0, 0, -1, false), '\\n')
    io.write(line, '\t', out, '\t', cur[1] - 1, ',', cur[2], '\n')
  end
end
