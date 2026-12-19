// lua32.c -- plain Lua on this computer, with the cart's Lua: 5.4.8 built
// as the cart builds it (lua_vm.c, lua_libs.c and lua/cvlua_conf.h: 32-bit
// numbers, the same libraries, the same limits), with no screen, sound or
// card. tools/lua32.sh builds and runs it. It's for a game's tests on
// a computer: its logic, run fast, with lua/test/cartstub.lua standing in
// for the cart's functions (docs/lua.md, "Testing a game").
//
//   lua32 SCRIPT.lua [ARG ...]
//
// What it adds to Lua's libraries (base, string, table, math, coroutine):
//   arg            the script's arguments (arg[0] is the script)
//   require(name)  name.lua (dots are folders), from the script's folder,
//                  then the folders in LUA32_PATH (separated by ;), then
//                  this file's folder (so require("cartstub") works)
//   host_clock()   seconds since the start, for timing
//   host_seed()    the seed the cart would give a script, two integers
//                  (LUA_SEED and LUA_SEED2 here, or the time)
//   host_read(path)  a file's bytes, or nil (there's no io library)
//   host_font()    the cart's font: 95 strings of 8 bytes, space to ~, a
//                  byte a row and bit 7 the left pixel (the SDK's cvfont.c)
// loadfile and dofile read a file from here, or else from the script's
// folder. math.random is seeded as the cart seeds
// it, from LUA_SEED and LUA_SEED2 here (or the time): the same seeds give the same
// numbers as lua/test/run.sh's and sim/test.sh's runs.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#undef time                             // (cvlua_conf.h makes Lua's time() the seed: here it's the C library's)

#include "cvfont.c"                     // the SDK's font, for host_font()

#ifndef LUA32_HERE
#define LUA32_HERE "."
#endif

static char base[1024];                 // the script's folder

void cvlua_write(const char *s, size_t n) { fwrite(s, 1, n, stdout); }
void cvlua_write_error(const char *fmt, const char *arg) { fprintf(stderr, fmt, arg); fflush(stderr); }
unsigned int cvlua_seed(void) {
    const char *e = getenv("LUA_SEED");
    return e ? (unsigned)strtoul(e, NULL, 0) : (unsigned)clock() ^ (unsigned)time(NULL);
}
// as lua/port.c has it on a computer: LUA_SEED2, or 0 with LUA_SEED
static unsigned int cvlua_seed2(void) {
    const char *e = getenv("LUA_SEED2");
    if (e) return (unsigned)strtoul(e, NULL, 0);
    if (getenv("LUA_SEED")) return 0;
    return (unsigned)clock() * 2654435761u ^ (unsigned)time(NULL) >> 7;
}
int cvlua_resume(lua_State *L, lua_State *from, int nargs, int *nresults) { return lua_resume(L, from, nargs, nresults); }

static void join(char *out, size_t max, const char *dir, const char *name) {
    if (name[0] == '/' || (name[0] && name[1] == ':') || !dir[0]) snprintf(out, max, "%s", name);
    else snprintf(out, max, "%s/%s", dir, name);
}

static int found(const char *path);

// a name that isn't there from here is looked for in the script's folder
int cvlua_loadfilex(lua_State *L, const char *filename, const char *mode) {
    if (!filename || found(filename)) return luaL_loadfilex(L, filename, mode);
    char path[2048];
    join(path, sizeof path, base, filename);
    return luaL_loadfilex(L, path, mode);
}

static double clock0;
static int l_host_clock(lua_State *L) {
    struct timespec t;
    timespec_get(&t, TIME_UTC);
    const double now = (double)t.tv_sec + t.tv_nsec / 1e9;
    if (clock0 == 0) clock0 = now;
    lua_pushnumber(L, (lua_Number)(now - clock0));
    return 1;
}

static int l_host_read(lua_State *L) {
    FILE *f = fopen(luaL_checkstring(L, 1), "rb");
    if (!f) return 0;
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, f)) > 0) luaL_addlstring(&b, chunk, n);
    fclose(f);
    luaL_pushresult(&b);
    return 1;
}

static int l_host_font(lua_State *L) {
    lua_createtable(L, 95, 0);
    for (int i = 0; i < 95; i++) {
        lua_pushlstring(L, (const char *)cvfont[i], 8);
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}

static int l_host_seed(lua_State *L) {
    lua_pushinteger(L, (lua_Integer)cvlua_seed());
    lua_pushinteger(L, (lua_Integer)cvlua_seed2());
    return 2;
}

static int found(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static int l_require(lua_State *L) {
    const char *name = luaL_checkstring(L, 1);
    lua_getfield(L, LUA_REGISTRYINDEX, "lua32.loaded");
    lua_getfield(L, -1, name);
    if (!lua_isnil(L, -1)) return 1;
    lua_pop(L, 1);
    char rel[512], path[2048];
    snprintf(rel, sizeof rel, "%s.lua", name);
    for (char *p = rel; *p && strcmp(p, ".lua"); p++)
        if (*p == '.') *p = '/';
    const char *list = getenv("LUA32_PATH");
    char dirs[4096];
    snprintf(dirs, sizeof dirs, "%s;%s;%s", base, list ? list : "", LUA32_HERE);
    path[0] = 0;
    for (char *d = strtok(dirs, ";"); d; d = strtok(NULL, ";")) {
        join(path, sizeof path, d, rel);
        if (found(path)) break;
        path[0] = 0;
    }
    if (!path[0]) return luaL_error(L, "require: no %s in the script's folder, LUA32_PATH or %s", rel, LUA32_HERE);
    if (luaL_loadfilex(L, path, "t") != LUA_OK) return lua_error(L);
    lua_pushstring(L, name);
    lua_call(L, 1, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name);
    return 1;
}

static int traceback(lua_State *L) {
    luaL_traceback(L, L, lua_tostring(L, 1), 1);
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: lua32 SCRIPT.lua [ARG ...]\n");
        return 2;
    }
    snprintf(base, sizeof base, "%s", argv[1]);
    char *slash = strrchr(base, '/');
    if (slash) *slash = 0;
    else strcpy(base, ".");
    lua_State *L = luaL_newstate();
    static const luaL_Reg LIBS[] = {{LUA_GNAME, luaopen_base}, {LUA_TABLIBNAME, luaopen_table},
                                    {LUA_STRLIBNAME, luaopen_string}, {LUA_MATHLIBNAME, luaopen_math},
                                    {LUA_COLIBNAME, luaopen_coroutine}, {NULL, NULL}};
    for (const luaL_Reg *l = LIBS; l->func; l++) {
        luaL_requiref(L, l->name, l->func, 1);
        lua_pop(L, 1);
    }
    // math.random seeded as the cart seeds it for each script (lua/main.c)
    lua_getglobal(L, "math");
    lua_getfield(L, -1, "randomseed");
    lua_pushinteger(L, (lua_Integer)cvlua_seed());
    lua_pushinteger(L, (lua_Integer)cvlua_seed2());
    lua_call(L, 2, 0);
    lua_pop(L, 1);
    lua_newtable(L);
    lua_setfield(L, LUA_REGISTRYINDEX, "lua32.loaded");
    lua_register(L, "require", l_require);
    lua_register(L, "host_clock", l_host_clock);
    lua_register(L, "host_seed", l_host_seed);
    lua_register(L, "host_read", l_host_read);
    lua_register(L, "host_font", l_host_font);
    lua_newtable(L);
    for (int i = 1; i < argc; i++) {
        lua_pushstring(L, argv[i]);
        lua_rawseti(L, -2, i - 1);
    }
    lua_setglobal(L, "arg");
    lua_pushcfunction(L, traceback);
    if (luaL_loadfilex(L, argv[1], "t") != LUA_OK) {
        fprintf(stderr, "%s\n", lua_tostring(L, -1));
        return 1;
    }
    for (int i = 2; i < argc; i++) lua_pushstring(L, argv[i]);
    const int status = lua_pcall(L, argc - 2, 0, 1);
    if (status != LUA_OK) fprintf(stderr, "%s\n", lua_tostring(L, -1));
    lua_close(L);
    return status == LUA_OK ? 0 : 1;
}
