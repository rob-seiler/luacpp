#!/usr/bin/env lua
-- Fixture for FileLoadingTest: luaL_loadfile skips a first line starting
-- with '#'; line numbers still count it. The error() call is on line 5.
x = 7
error("boom from shebang.lua")
