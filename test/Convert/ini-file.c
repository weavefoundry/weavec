// An INI file read into sections and keys, looked up and printed.
// RUN: %convert %s
/* Reads an INI file into sections and keys, looks up and prints them. */
#include <ctype.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *name;
    char *value;
} Pair;

typedef struct {
    char *name;
    Pair *pairs;
    size_t npairs, cap;
} Section;

typedef struct {
    Section *sections;
    size_t nsections, cap;
    int error_line;
} Ini;

static char *trim(char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1]))
        end--;
    *end = '\0';
    return s;
}

static Section *section_add(Ini *ini, const char *name)
{
    if (ini->nsections == ini->cap) {
        size_t cap = ini->cap ? ini->cap * 2 : 4;
        Section *grown = realloc(ini->sections, cap * sizeof *grown);
        if (!grown)
            return NULL;
        ini->sections = grown;
        ini->cap = cap;
    }
    Section *s = &ini->sections[ini->nsections];
    memset(s, 0, sizeof *s);
    s->name = strdup(name);
    if (!s->name)
        return NULL;
    ini->nsections++;
    return s;
}

static Section *section_find(Ini *ini, const char *name)
{
    for (size_t i = 0; i < ini->nsections; i++)
        if (strcmp(ini->sections[i].name, name) == 0)
            return &ini->sections[i];
    return NULL;
}

static bool pair_set(Section *s, const char *name, const char *value)
{
    for (size_t i = 0; i < s->npairs; i++) {
        if (strcmp(s->pairs[i].name, name) == 0) {
            char *copy = strdup(value);
            if (!copy)
                return false;
            free(s->pairs[i].value);
            s->pairs[i].value = copy;
            return true;
        }
    }
    if (s->npairs == s->cap) {
        size_t cap = s->cap ? s->cap * 2 : 4;
        Pair *grown = realloc(s->pairs, cap * sizeof(Pair));
        if (!grown)
            return false;
        s->pairs = grown;
        s->cap = cap;
    }
    Pair p = { strdup(name), strdup(value) };
    if (!p.name || !p.value) {
        free(p.name);
        free(p.value);
        return false;
    }
    s->pairs[s->npairs++] = p;
    return true;
}

bool ini_parse(Ini *ini, const char *text)
{
    memset(ini, 0, sizeof *ini);
    Section *current = section_add(ini, "");
    if (!current)
        return false;
    char *copy = strdup(text);
    if (!copy)
        return false;
    int line = 0;
    char *save = NULL;
    for (char *l = strtok_r(copy, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        line++;
        char *s = trim(l);
        if (*s == '\0' || *s == ';' || *s == '#')
            continue;
        if (*s == '[') {
            char *close = strchr(s, ']');
            if (!close) {
                ini->error_line = line;
                break;
            }
            *close = '\0';
            current = section_find(ini, s + 1);
            if (!current)
                current = section_add(ini, s + 1);
            if (!current)
                break;
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) {
            ini->error_line = line;
            break;
        }
        *eq = '\0';
        if (!pair_set(current, trim(s), trim(eq + 1)))
            break;
    }
    free(copy);
    return ini->error_line == 0;
}

const char *ini_get(Ini *ini, const char *section, const char *name, const char *fallback)
{
    Section *s = section_find(ini, section);
    if (!s)
        return fallback;
    for (size_t i = 0; i < s->npairs; i++)
        if (strcmp(s->pairs[i].name, name) == 0)
            return s->pairs[i].value;
    return fallback;
}

void ini_free(Ini *ini)
{
    for (size_t i = 0; i < ini->nsections; i++) {
        Section *s = &ini->sections[i];
        for (size_t j = 0; j < s->npairs; j++) {
            free(s->pairs[j].name);
            free(s->pairs[j].value);
        }
        free(s->pairs);
        free(s->name);
    }
    free(ini->sections);
    memset(ini, 0, sizeof *ini);
}

int main(void)
{
    static const char text[] =
        "; comment\nname = demo\n[server]\nhost = example.org\nport=8080\n"
        "\n[paths]\nroot = /srv/www \nlog = /var/log/x\n[server]\nport = 9090\n";
    Ini ini;
    if (!ini_parse(&ini, text))
        printf("error on line %d\n", ini.error_line);
    for (size_t i = 0; i < ini.nsections; i++) {
        printf("[%s]\n", ini.sections[i].name);
        for (size_t j = 0; j < ini.sections[i].npairs; j++)
            printf("  %s = '%s'\n", ini.sections[i].pairs[j].name, ini.sections[i].pairs[j].value);
    }
    printf("%s %s\n", ini_get(&ini, "server", "port", "80"), ini_get(&ini, "server", "tls", "off"));
    ini_free(&ini);
    if (!ini_parse(&ini, "a=1\nbroken\n"))
        printf("error on line %d\n", ini.error_line);
    ini_free(&ini);
    return 0;
}
