function postostring(pos)
  return pos.x .. " " .. pos.y .. " " .. pos.z
end

function dirtostring(dir)
  for k,v in pairs(Directions) do
    if v == dir then
      return k
    end
  end
end

-- ---------------------------------------------------------------------------
-- Marcacao de nome de item nas mensagens do servidor (RubinOT)
--
-- O RubinOT manda os nomes de item embutidos no texto no formato "{id|nome}".
-- Medido no client vivo (C:/dev/client_log.txt), 0xB4 code=31 -> mode=29
-- (Otc::MessageLoot):
--   [msg] code=31 mode=29: Loot of a winter wolf: {3577|meat}, {10295|winter wolf fur}
--   [msg] code=31 mode=29: Loot of a polar bear: {3577|2 meat}, {3582|ham}
-- Sem tratamento o jogador le a marcacao crua. Note que o "nome" pode ter
-- espacos e ate a contagem junto ("2 meat"), entao ele vai inteiro.
--
-- ATENCAO ao padrao: as falas de NPC usam "{palavra}" SEM o "id|" e NAO podem
-- casar aqui, senao o realce/clique de NPC (getNewHighlightedText + npcWords em
-- modules/game_console/console.lua) quebraria. Por isso o "%d+|" e obrigatorio.
-- O "[^{}]*" tambem impede que um "{" perdido faca o match atravessar chaves.
ITEM_MARKUP_PATTERN = "{(%d+)|([^{}]*)}"

-- Cor embutida pelo servidor, estilo BBCode. Medido nos logs de producao
-- (2026-09-05 a 07): das mensagens do servidor, a UNICA marcacao deste tipo que
-- aparece e [color], 91 aberturas e 91 fechamentos, nenhuma aninhada e nenhuma
-- com mais de uma por linha. Exemplo real, na segunda linha do look:
--   You see yourself. You are a knight.
--   [color=#d4c395]Newbie[/color] on prestige arena.
-- O "%x%x%x%x%x%x" exige exatamente 6 digitos hexadecimais: e o que o servidor
-- manda, e recusar o resto evita pintar com lixo (stdext::cast<Color> devolveria
-- branco em silencio e a marcacao sumiria sem cor nenhuma, que e pior que ver a
-- tag). O ".-" e nao-guloso, entao duas marcacoes na mesma linha nao viram uma.
COLOR_MARKUP_PATTERN = "%[color=(#%x%x%x%x%x%x)%](.-)%[/color%]"
COLOR_MARKUP_ABERTURA = "%[color=(#%x%x%x%x%x%x)%]"

-- Cor do nome de item realcado. Branco: a linha de loot chega verde
-- (MessageSettings.centerGreen) e o branco destaca sem prometer clique -- o
-- azul "#1f9ffe" e reservado, neste fork, para o que e clicavel (fala de NPC).
ITEM_HIGHLIGHT_COLOR = '#ffffff'

-- Devolve (textoLimpo, segmentos). Segmentos e uma lista na ordem do texto,
-- cada um { text = "...", itemId = <numero ou nil>, color = "#rrggbb" ou nil };
-- itemId ~= nil marca os pedacos que sao nome de item, color ~= nil marca os que
-- o servidor mandou coloridos. Se nao houver marcacao nenhuma devolve
-- (textoOriginal, nil), e o chamador segue o caminho antigo sem custo.
function parseItemMarkup(text)
  if type(text) ~= 'string' then return text, nil end
  local temItem = text:find('|', 1, true)
  local temCor = text:find('[color=', 1, true)
  -- Caminho rapido: a esmagadora maioria das mensagens nao tem marcacao
  -- nenhuma, e sai daqui sem alocar nada.
  if not temItem and not temCor then
    return text, nil
  end

  local segments = {}
  local plain = {}
  local pos = 1

  local function empurra(seg)
    table.insert(segments, seg)
    table.insert(plain, seg.text)
  end

  while true do
    local si, ei, id, name = text:find(ITEM_MARKUP_PATTERN, pos)
    local sc, ec, cor, dentro = text:find(COLOR_MARKUP_PATTERN, pos)

    -- Qual das duas marcacoes comeca antes? Decidir a cada volta e o que
    -- permite as duas se misturarem na mesma linha em qualquer ordem.
    local usaCor
    if si and sc then usaCor = sc < si
    elseif sc then usaCor = true
    elseif si then usaCor = false
    else break end

    local s = usaCor and sc or si
    local e = usaCor and ec or ei
    if s > pos then
      empurra({ text = text:sub(pos, s - 1) })
    end

    if usaCor then
      -- O trecho colorido pode conter nome de item. Resolvo recursivamente (o
      -- texto interno e estritamente menor, entao termina) e a cor explicita
      -- vale para os pedacos que nao tem cor propria.
      local dentroPlain, dentroSegs = parseItemMarkup(dentro)
      if dentroSegs then
        for _, sg in ipairs(dentroSegs) do
          sg.color = sg.color or cor
          empurra(sg)
        end
      elseif #dentroPlain > 0 then
        empurra({ text = dentroPlain, color = cor })
      end
    else
      empurra({ text = name, itemId = tonumber(id) })
    end
    pos = e + 1
  end

  -- Abertura sem fechamento: o padrao acima nao casa, e sem este ramo a tag
  -- ficaria visivel na tela -- exatamente o defeito que estamos consertando.
  -- Pinta dali ate o fim, que e o que o jogador esperaria ver.
  if temCor then
    local sa, ea, cor = text:find(COLOR_MARKUP_ABERTURA, pos)
    if sa then
      if sa > pos then empurra({ text = text:sub(pos, sa - 1) }) end
      local resto = text:sub(ea + 1)
      if #resto > 0 then empurra({ text = resto, color = cor }) end
      pos = #text + 1
    end
  end

  -- "|" no texto sem ser marcacao de item: nada a fazer.
  if #segments == 0 then
    return text, nil
  end

  if pos <= #text then
    local rest = text:sub(pos)
    table.insert(segments, { text = rest })
    table.insert(plain, rest)
  end

  return table.concat(plain), segments
end

-- Converte os segmentos no formato plano que UIWidget:setColoredText espera:
--   { texto1, cor1, texto2, cor2, ... }
function getItemHighlightedText(segments, color, highlightColor)
  local data = {}
  if not segments then return data end
  color = color or '#ffffff'
  highlightColor = highlightColor or ITEM_HIGHLIGHT_COLOR
  for _, segment in ipairs(segments) do
    -- Segmento vazio e descartado de proposito: setColoredText empilharia duas
    -- trocas de cor na mesma posicao, sem texto entre elas.
    if #segment.text > 0 then
      table.insert(data, segment.text)
      -- Ordem de precedencia: cor que o SERVIDOR mandou > realce de item > cor
      -- base da fala. O servidor foi explicito; nao cabe ao client discordar.
      table.insert(data, segment.color or (segment.itemId and highlightColor or color))
    end
  end
  return data
end