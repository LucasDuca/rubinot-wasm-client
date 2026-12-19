-- O client registra a lib do Lua 5.2 com o nome `bit32` (luaopen_bit32 em
-- framework/luaengine/luainterface.cpp), mas os scripts de bot da comunidade
-- (cavebot, vBot, ...) usam o nome do LuaJIT, `bit`. Sem esse alias todo
-- script que chama bit.band morre com "attempt to index global 'bit'" --
-- era o erro em loop do cavebot_1.3 em player_conditions.lua:7.
-- Diferenca de semantica: bit32 devolve resultado sem sinal em 32 bits e o
-- LuaJIT devolve com sinal. Para os usos dos bots (testar flags com > 0) da
-- na mesma; tobit normaliza quando alguem depender do valor cru.
if not bit and bit32 then
  bit = {
    band = bit32.band,
    bor = bit32.bor,
    bxor = bit32.bxor,
    bnot = bit32.bnot,
    lshift = bit32.lshift,
    rshift = bit32.rshift,
    arshift = bit32.arshift,
    rol = bit32.lrotate,
    ror = bit32.rrotate,
    btest = bit32.btest,
    extract = bit32.extract,
    replace = bit32.replace,
    tobit = function(x) return bit32.band(x, 0xFFFFFFFF) end,
    tohex = function(x, n) return string.format('%0' .. math.abs(n or 8) .. 'x', bit32.band(x, 0xFFFFFFFF)) end,
    bswap = function(x)
      return bit32.bor(bit32.lshift(bit32.band(x, 0xFF), 24),
                       bit32.lshift(bit32.band(bit32.rshift(x, 8), 0xFF), 16),
                       bit32.lshift(bit32.band(bit32.rshift(x, 16), 0xFF), 8),
                       bit32.band(bit32.rshift(x, 24), 0xFF))
    end,
  }
end

Bit = {}

function Bit.bit(p)
  return 2 ^ p
end

function Bit.hasBit(x, p)
  return x % (p + p) >= p
end

function Bit.setbit(x, p)
  return Bit.hasBit(x, p) and x or x + p
end

function Bit.clearbit(x, p)
  return Bit.hasBit(x, p) and x - p or x
end