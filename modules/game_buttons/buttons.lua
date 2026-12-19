buttonsWindow = nil
contentsPanel = nil

function init()
  buttonsWindow = g_ui.loadUI('buttons', modules.game_interface.getRightPanel())
  buttonsWindow:disableResize()
  buttonsWindow:setup()
  contentsPanel = buttonsWindow.contentsPanel
  if not buttonsWindow.forceOpen or not contentsPanel.buttons then
    buttonsWindow:close()
  end
end

function terminate()
  buttonsWindow:destroy()
end

function takeButtons(buttons)
  if not buttonsWindow.forceOpen or not contentsPanel.buttons then return end
  for i, button in ipairs(buttons) do
    takeButton(button, true)
  end
  updateOrder()
end

function takeButton(button, dontUpdateOrder)
  if not buttonsWindow.forceOpen or not contentsPanel.buttons then return end
  button:setParent(contentsPanel.buttons)
  if not dontUpdateOrder then
    updateOrder()
  end
end

function updateOrder()
   local children = contentsPanel.buttons:getChildren()
   table.sort(children, function(a, b)
    return (a.index or 1000) < (b.index or 1000)
   end)
   contentsPanel.buttons:reorderChildren(children)
   local visibleCount = 0
   for _, child in ipairs(children) do
    if child:isVisible() then
      visibleCount = visibleCount + 1
    end
   end
   -- A janela nasce com 26 de altura (uma linha, ver 40-gamebuttons.otui) e a
   -- regra antiga so a aumentava UMA vez, 22 px, e apenas se a altura ainda
   -- fosse menor que 30. Isso dava conta de ate duas linhas. Com os botoes
   -- novos (imbuing, outfit, bug report, daily reward, RTC helper) passamos de
   -- 19, e os ultimos ficavam recortados -- criados e invisiveis, que foi
   -- exatamente o "cade o botao?".
   --
   -- Agora a altura sai da CONTA: quantos cabem por linha, quantas linhas
   -- precisam, mais a moldura da janela (a diferenca entre a altura dela e a
   -- do painel interno).
   local painel = contentsPanel.buttons
   local lado = 26                                   -- TopButton e 26x26
   local largura = painel:getWidth()
   if largura and largura > lado then
     local porLinha = math.max(1, math.floor(largura / lado))
     local linhas = math.max(1, math.ceil(visibleCount / porLinha))
     local moldura = buttonsWindow:getHeight() - painel:getHeight()
     if moldura < 0 then moldura = 0 end
     local alvo = linhas * lado + moldura
     if buttonsWindow:getHeight() < alvo then
       buttonsWindow:setHeight(alvo)
     end
   elseif visibleCount > 6 and buttonsWindow:getHeight() < 30 then
     -- largura ainda nao calculada (primeira passagem do layout): mantem o
     -- comportamento antigo para nao ficar sem nenhum crescimento.
     buttonsWindow:setHeight(buttonsWindow:getHeight() + 22)
   end
end