local context = G.botContext

context.getSoundChannel = function()
  if not g_sounds then
    return
  end
  return g_sounds.getChannel(SoundChannels.Bot)
end

-- REVERTIDO EM 06/08 22:5x -- NAO REINTRODUZIR SEM TESTE AUDIVEL.
--
-- Eu tinha posto um g_sounds.preload(file) aqui para o alarme tocar com a aba
-- em segundo plano: sem pre-carga o som vira StreamSoundSource, que depende do
-- loop principal reabastecer a fila, e o navegador estrangula o loop de aba
-- oculta. O raciocinio continua valendo -- mas o efeito medido foi pior: com a
-- pre-carga o alarme parou de tocar TAMBEM em primeiro plano.
--
-- Ou seja, o caminho bufferizado (SoundSource com buffer completo) nao funciona
-- neste build WASM, enquanto o de streaming funciona. Ler o codigo nao explicou:
-- OggSoundFile::read preenche o buffer inteiro em laco e fillBuffer confere o
-- erro do alBufferData. A falha esta na ponte OpenAL->Web Audio do Emscripten,
-- que so da para investigar com o client rodando e o console aberto.
--
-- Ficar sem alarme nenhum e pior que ter alarme so com a aba na frente, entao
-- volta o comportamento que funcionava. O caminho certo para o segundo plano
-- provavelmente nao passa pelo OpenAL, e sim por tocar o .ogg direto no Web
-- Audio pelo shell.html, que nao depende do loop do jogo.
context.playSound = function(file)
  local botSoundChannel = context.getSoundChannel()
  if not botSoundChannel then
    return
  end

  -- Tenta primeiro o Web Audio do navegador (shell.html), que toca com a aba em
  -- segundo plano porque nao depende do loop do jogo. So devolve true quando
  -- realmente assumiu; na primeira vez de cada arquivo devolve false enquanto
  -- decodifica, e ai o OpenAL abaixo toca na hora. Nao existe caso de "os dois
  -- tocarem juntos" nem de "nenhum tocar".
  if g_sounds.playBrowser and g_sounds.playBrowser(file) then
    return botSoundChannel
  end

  botSoundChannel:setEnabled(true)
  botSoundChannel:stop(0)
  botSoundChannel:play(file, 0, 1.0)
  return botSoundChannel
end

context.stopSound = function()
  local botSoundChannel = context.getSoundChannel()
  if not botSoundChannel then
    return
  end
  botSoundChannel:stop()
end

context.playAlarm = function()
  return context.playSound("/sounds/alarm.ogg")
end
