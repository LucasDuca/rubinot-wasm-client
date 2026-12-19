local gameStart = 0

function init()
  -- onAddItem/onRemoveItem passaram a ser ligados aqui de proposito.
  -- Antes o UNICO caminho de redesenho era onSizeChange; qualquer buraco nesse
  -- callback (ou um container sem window ligada) deixava o widget do slot
  -- desenhando um item que ja nao existe mais em Container::m_items.
  connect(Container, { onOpen = onContainerOpen,
                       onClose = onContainerClose,
                       onSizeChange = onContainerChangeSize,
                       onAddItem = onContainerAddItem,
                       onRemoveItem = onContainerRemoveItem,
                       onUpdateItem = onContainerUpdateItem })
  connect(g_game, {
    onGameStart = markStart,
    onGameEnd = clean
  })

  reloadContainers()
end

function terminate()
  disconnect(Container, { onOpen = onContainerOpen,
                          onClose = onContainerClose,
                          onSizeChange = onContainerChangeSize,
                          onAddItem = onContainerAddItem,
                          onRemoveItem = onContainerRemoveItem,
                          onUpdateItem = onContainerUpdateItem })
  disconnect(g_game, { 
    onGameStart = markStart,
    onGameEnd = clean
  })
end

function reloadContainers()
  clean()
  for _,container in pairs(g_game.getContainers()) do
    onContainerOpen(container)
  end
end

function clean()
  for containerid,container in pairs(g_game.getContainers()) do
    destroy(container)
  end
end

function markStart()
  gameStart = g_clock.millis()
end

function destroy(container)
  if container.window then
    container.window:destroy()
    container.window = nil
    container.itemsPanel = nil
  end
end

function refreshContainerItems(container)
  local panel = container.itemsPanel
  if not panel or panel:isDestroyed() then
    -- Este era o buraco silencioso: se a janela nao esta ligada a ESTE objeto
    -- Container (o C++ cria um Container novo a cada 0x6E), nenhum redesenho
    -- acontece e o item removido continua desenhado ate fechar/reabrir.
    g_logger.warning(string.format(
      '[cont-ui] cid=%d (%s) sem itemsPanel - janela fora de sincronia',
      container:getId(), container:getName()))
    return
  end

  -- Percorre pelos WIDGETS existentes, nao por getCapacity(): o painel foi
  -- montado com a capacity do momento do open, e o servidor pode mandar
  -- capacity diferente (ou mais itens que a capacity). O loop antigo indexava
  -- 'item'..slot ate capacity-1 e estourava com "attempt to index a nil value"
  -- no primeiro slot inexistente, abortando o refresh inteiro.
  local slot = 0
  while true do
    local itemWidget = panel:getChildById('item' .. slot)
    if not itemWidget then break end
    itemWidget:setItem(container:getItem(slot))
    slot = slot + 1
  end

  if container:hasPages() then
    refreshContainerPages(container)
  end
end

function toggleContainerPages(containerWindow, hasPages)
  if hasPages == containerWindow.pagePanel:isOn() then
    return
  end
  containerWindow.pagePanel:setOn(hasPages)
  if hasPages then
    containerWindow.miniwindowScrollBar:setMarginTop(containerWindow.miniwindowScrollBar:getMarginTop() + containerWindow.pagePanel:getHeight())
    containerWindow.contentsPanel:setMarginTop(containerWindow.contentsPanel:getMarginTop() + containerWindow.pagePanel:getHeight())  
  else  
    containerWindow.miniwindowScrollBar:setMarginTop(containerWindow.miniwindowScrollBar:getMarginTop() - containerWindow.pagePanel:getHeight())
    containerWindow.contentsPanel:setMarginTop(containerWindow.contentsPanel:getMarginTop() - containerWindow.pagePanel:getHeight())
  end
end

function refreshContainerPages(container)
  local currentPage = 1 + math.floor(container:getFirstIndex() / container:getCapacity())
  local pages = 1 + math.floor(math.max(0, (container:getSize() - 1)) / container:getCapacity())
  container.window:recursiveGetChildById('pageLabel'):setText(string.format('Page %i of %i', currentPage, pages))

  local prevPageButton = container.window:recursiveGetChildById('prevPageButton')
  if currentPage == 1 then
    prevPageButton:setEnabled(false)
  else
    prevPageButton:setEnabled(true)
    prevPageButton.onClick = function() g_game.seekInContainer(container:getId(), container:getFirstIndex() - container:getCapacity()) end
  end

  local nextPageButton = container.window:recursiveGetChildById('nextPageButton')
  if currentPage >= pages then
    nextPageButton:setEnabled(false)
  else
    nextPageButton:setEnabled(true)
    nextPageButton.onClick = function() g_game.seekInContainer(container:getId(), container:getFirstIndex() + container:getCapacity()) end
  end
  
  local pagePanel = container.window:recursiveGetChildById('pagePanel')
  if pagePanel then
    pagePanel.onMouseWheel = function(widget, mousePos, mouseWheel)
      if pages == 1 then return end
      if mouseWheel == MouseWheelUp then
        return prevPageButton.onClick()
      else
        return nextPageButton.onClick()
      end
    end
  end
end

function onContainerOpen(container, previousContainer)
  local containerWindow
  -- O ramo antigo era "if previousContainer then containerWindow =
  -- previousContainer.window". Se o container anterior existia mas ja tinha
  -- perdido a window (clean(), destroy(), reload de modulo, ou um open que
  -- abortou no meio), containerWindow virava nil e a funcao morria no
  -- setId() logo abaixo -- ANTES de 'container.window = containerWindow'.
  -- Resultado: a janela na tela ficava orfa, nenhum Container apontava pra
  -- ela, e a partir dai add/remove/size nao redesenhavam mais nada.
  if previousContainer and previousContainer.window and not previousContainer.window:isDestroyed() then
    containerWindow = previousContainer.window
    previousContainer.window = nil
    previousContainer.itemsPanel = nil
  else
    if previousContainer then
      previousContainer.window = nil
      previousContainer.itemsPanel = nil
    end

    local containerPanelParent = modules.game_interface.getContainerPanel()
    -- Se sobrou uma janela orfa com este id, destroi antes de criar a nova
    -- para nao empilhar duplicatas invisiveis no painel.
    local orphan = containerPanelParent:getChildById('container' .. container:getId())
    if orphan then
      orphan:destroy()
    end
    containerWindow = g_ui.createWidget('ContainerWindow', containerPanelParent)

    -- white border flash effect
    containerWindow:setBorderWidth(2)
    containerWindow:setBorderColor("#FFFFFF")
    scheduleEvent(function() 
      if containerWindow then
        containerWindow:setBorderWidth(0)
      end
    end, 300)
  end
  
  containerWindow:setId('container' .. container:getId())
  if gameStart + 1000 < g_clock.millis() then
    containerWindow:clearSettings()
  end
  
  local containerPanel = containerWindow:getChildById('contentsPanel')
  local containerItemWidget = containerWindow:getChildById('containerItemWidget')
  containerWindow.onClose = function()
    g_game.close(container)
    containerWindow:hide()
  end
  containerWindow.onDrop = function(container, widget, mousePos)
    if containerPanel:getChildByPos(mousePos) then
      return false
    end
    local child = containerPanel:getChildByIndex(-1)
    if child then
      child:onDrop(widget, mousePos, true)        
    end
  end
  
  containerWindow.onMouseRelease = function(widget, mousePos, mouseButton)
    if mouseButton == MouseButton4 then
      if container:hasParent() then
        return g_game.openParent(container)
      end
    elseif mouseButton == MouseButton5 then
      for i, item in ipairs(container:getItems()) do
        if item:isContainer() then
          return g_game.open(item, container)
        end
      end
    end
  end

  -- this disables scrollbar auto hiding
  local scrollbar = containerWindow:getChildById('miniwindowScrollBar')
  scrollbar:mergeStyle({ ['$!on'] = { }})

  local upButton = containerWindow:getChildById('upButton')
  upButton.onClick = function()
    g_game.openParent(container)
  end
  upButton:setVisible(container:hasParent())

  local name = container:getName()
  name = name:sub(1,1):upper() .. name:sub(2)
  containerWindow:setText(name)

  containerItemWidget:setItem(container:getContainerItem())

  containerPanel:destroyChildren()
  for slot=0,container:getCapacity()-1 do
    local itemWidget = g_ui.createWidget('Item', containerPanel)
    itemWidget:setId('item' .. slot)
    itemWidget:setItem(container:getItem(slot))
    itemWidget:setMargin(0)
    itemWidget.position = container:getSlotPosition(slot)

    if not container:isUnlocked() then
      itemWidget:setBorderColor('red')
    end
  end

  container.window = containerWindow
  container.itemsPanel = containerPanel

  toggleContainerPages(containerWindow, container:hasPages())
  refreshContainerPages(container)

  local layout = containerPanel:getLayout()
  local cellSize = layout:getCellSize()
  containerWindow:setContentMinimumHeight(cellSize.height)
  containerWindow:setContentMaximumHeight(cellSize.height*layout:getNumLines())

  if container:hasPages() then
    local height = containerWindow.miniwindowScrollBar:getMarginTop() + containerWindow.pagePanel:getHeight()+17
    if containerWindow:getHeight() < height then
      containerWindow:setHeight(height)
    end
  end

  if not previousContainer then
    local filledLines = math.max(math.ceil(container:getItemsCount() / layout:getNumColumns()), 1)
    containerWindow:setContentHeight(filledLines*cellSize.height)
  end

  containerWindow:setup()
end

function onContainerClose(container)
  destroy(container)
end

function onContainerChangeSize(container, size)
  if not container.window then return end
  refreshContainerItems(container)
end

-- Add e remove redesenham a JANELA INTEIRA, nunca so o widget do 'slot'.
-- Desde que Container::onAddItem passou a inserir na posicao real
-- (m_items.insert(begin + slot)) em vez do antigo push_front/push_back, uma
-- insercao ou um erase no meio DESLOCA todos os slots seguintes. Mexer so no
-- widget do slot deixaria o resto da lista fora de sincronia -- exatamente a
-- premissa antiga que o Lua ainda carregava.
function onContainerAddItem(container, slot, item)
  refreshContainerItems(container)
end

function onContainerRemoveItem(container, slot, item)
  refreshContainerItems(container)
end

function onContainerUpdateItem(container, slot, item, oldItem)
  -- update nao desloca nada, entao o update por slot continua correto.
  local panel = container.itemsPanel
  if not panel or panel:isDestroyed() then return end
  local itemWidget = panel:getChildById('item' .. slot)
  if not itemWidget then return end
  itemWidget:setItem(item)
end
