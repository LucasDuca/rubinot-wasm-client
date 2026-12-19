-- Janela de escolha de vocacao do RubinOT.
--
-- No client oficial isto e C++ nativo (classe TVocationWindow), nao um modulo
-- Lua -- por isso nunca apareceu no nosso port por mais que o protocolo
-- estivesse certo. Reconstruida aqui a partir do comportamento observado:
--
--   ABRIR   servidor manda 0xDC (TutorialHint) com sub-id 2. Nao ha condicao
--           local: TVocationWindow::init nao testa vocation, level nem posicao;
--           a unica funcao que torna a janela visivel tem uma unica xref, que e
--           a do 0xDC.
--   ESCOLHER  client manda 0x6E + u8 id. O servidor nao responde nada para
--           fechar, entao quem fecha e a propria janela.
--
-- Ids: 1=Knight 2=Paladin 3=Sorcerer 4=Druid 5=Monk (numeracao do fork).

vocationWindow = nil

function init()
  connect(g_game, { onTutorialHint = onTutorialHint,
                    onGameEnd      = hide })
  vocationWindow = g_ui.displayUI('vocation')
  vocationWindow:hide()
end

function terminate()
  disconnect(g_game, { onTutorialHint = onTutorialHint,
                       onGameEnd      = hide })
  if vocationWindow then
    vocationWindow:destroy()
    vocationWindow = nil
  end
end

function onTutorialHint(id)
  if id ~= TutorialHintRubinotVocationWindow then return end
  if not vocationWindow then return end
  vocationWindow:show()
  vocationWindow:raise()
  vocationWindow:focus()
end

function show()
  if vocationWindow then
    vocationWindow:show()
    vocationWindow:raise()
    vocationWindow:focus()
  end
end

function hide()
  if vocationWindow then vocationWindow:hide() end
end

function selectVocation(vocationId)
  g_game.selectVocation(vocationId)
  hide()   -- o servidor nao manda nada de volta para fechar
end
