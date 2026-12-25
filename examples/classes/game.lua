-- The rules of the game. The classes are C++ (World.hpp), bound in main.cpp.

hero = Player("Ada", Vec2(0, 0))
hero.velocity = Vec2(1, 0)
world:add(hero)
world:add(Enemy("Wolf", Vec2(6, 4), 3))

-- C++ and Lua hold the same object.
local wolf = world:findEnemy("Wolf")
wolf.pos.x = wolf.pos.x + 1
print(wolf:describe())

world:onThink(function(enemy, player)
    local way = player.pos - enemy.pos
    if way:length() < 6 then
        enemy.mood = Mood.Chasing
        enemy.velocity = way:normalized() * 1.5
    else
        enemy.mood = Mood.Idle
        enemy.velocity = Vec2(0, 0)
    end
end)

world:onCollision(function(enemy, player)
    print("  " .. enemy.name .. " bites " .. player.name .. "!")
    player:damage(enemy.strength)
    enemy.pos = enemy.pos + Vec2(4, 4)
end)

-- Mistakes are errors with a message, not undefined behaviour.
local function try(what, f)
    local ok, message = pcall(f)
    print(what, ok and "ok" or message)
end
try("read-only:", function() hero.health = 100 end)
try("enum typo:", function() wolf.mood = Mood.Chasng end)
try("wrong type:", function() hero:damage("a lot") end)
