// lua_host.c -- runs a Lua file with the kit's Lua 5.4.8 (lua/vendor) and
// the little of io and os that dump.lua uses, for selftest.sh: dump.lua
// against fake_mame.lua, with no MAME. The vendored Lua has 32-bit numbers
// (lua/vendor/lua-5.4.8/VENDORED.md) where MAME's has 64, so the fake keeps
// its values small.
//
//   lua_host FILE.lua [ARG ...]        (the args as the global table arg)
//
// io.open(name, mode) gives a file with :write(...) and :close(); io.lines(name)
// its lines; os.getenv(name).
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

// what lua/cvlua_conf.h asks of the program
void cvlua_write(const char *s, size_t n) { fwrite(s, 1, n, stdout); }
void cvlua_write_error(const char *fmt, const char *arg) { fprintf(stderr, fmt, arg); fflush(stderr); }
unsigned int cvlua_seed(void) { return 12345u; }

#define FILE_MT "lua_host.file"

static FILE **file_of(lua_State *L) {
    FILE **p = (FILE **)luaL_checkudata(L, 1, FILE_MT);
    if (!*p) luaL_error(L, "the file is closed");
    return p;
}

static int f_write(lua_State *L) {
    FILE *f = *file_of(L);
    for (int i = 2, n = lua_gettop(L); i <= n; i++) {
        size_t len;
        const char *s = luaL_checklstring(L, i, &len);
        if (fwrite(s, 1, len, f) != len) return luaL_error(L, "write: %s", strerror(errno));
    }
    lua_settop(L, 1);
    return 1;
}

static int f_close(lua_State *L) {
    FILE **p = file_of(L);
    fclose(*p);
    *p = NULL;
    return 0;
}

static int f_gc(lua_State *L) {
    FILE **p = (FILE **)luaL_checkudata(L, 1, FILE_MT);
    if (*p) fclose(*p);
    *p = NULL;
    return 0;
}

static int io_open(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    const char *mode = luaL_optstring(L, 2, "r");
    FILE **p = (FILE **)lua_newuserdatauv(L, sizeof(FILE *), 0);
    *p = NULL;
    luaL_setmetatable(L, FILE_MT);
    *p = fopen(name, mode);
    if (!*p) {
        lua_pushnil(L);
        lua_pushfstring(L, "%s: %s", name, strerror(errno));
        return 2;
    }
    return 1;
}

// io.lines' iterator: the next line without its newline, nil at the end
static int lines_next(lua_State *L) {
    FILE **p = (FILE **)lua_touserdata(L, lua_upvalueindex(1));
    if (!*p) return 0;
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    int c, any = 0;
    while ((c = fgetc(*p)) != EOF && c != '\n') {
        luaL_addchar(&b, (char)c);
        any = 1;
    }
    if (c == EOF && !any) {
        fclose(*p);
        *p = NULL;
        return 0;
    }
    luaL_pushresult(&b);
    return 1;
}

static int io_lines(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    FILE **p = (FILE **)lua_newuserdatauv(L, sizeof(FILE *), 0);
    *p = NULL;
    luaL_setmetatable(L, FILE_MT);
    *p = fopen(name, "r");
    if (!*p) return luaL_error(L, "%s: %s", name, strerror(errno));
    lua_pushcclosure(L, lines_next, 1);
    return 1;
}

static int os_getenv(lua_State *L) {
    lua_pushstring(L, getenv(luaL_checkstring(L, 1)));
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: lua_host FILE.lua [ARG ...]\n");
        return 2;
    }
    lua_State *L = luaL_newstate();
    if (!L) return 1;
    luaL_requiref(L, LUA_GNAME, luaopen_base, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_settop(L, 0);
    luaL_newmetatable(L, FILE_MT);
    static const luaL_Reg methods[] = {{"write", f_write}, {"close", f_close}, {NULL, NULL}};
    luaL_newlib(L, methods);
    lua_setfield(L, -2, "__index");
    lua_pushcfunction(L, f_gc);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);
    static const luaL_Reg io[] = {{"open", io_open}, {"lines", io_lines}, {NULL, NULL}};
    luaL_newlib(L, io);
    lua_setglobal(L, "io");
    static const luaL_Reg os[] = {{"getenv", os_getenv}, {NULL, NULL}};
    luaL_newlib(L, os);
    lua_setglobal(L, "os");
    lua_createtable(L, argc, 0);
    for (int i = 1; i < argc; i++) {
        lua_pushstring(L, argv[i]);
        lua_rawseti(L, -2, i - 1);
    }
    lua_setglobal(L, "arg");
    int status = luaL_dofile(L, argv[1]);
    if (status != LUA_OK) fprintf(stderr, "lua_host: %s\n", lua_tostring(L, -1));
    lua_close(L);
    return status == LUA_OK ? 0 : 1;
}
