/*
 * norns_files.cc: see norns_files.h
 */
#include "norns_files.h"

#include <curl/curl.h>
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <string>
#include <vector>

#include "window_menu.h"

namespace {

std::atomic<bool> busy{false}; // one copy at a time

std::string base_url(void) {
    const char *host = getenv("NOODLES_NORNS_HOST");
    return std::string("http://") + (host && *host ? host : "norns.local") + ":5000/api/v1/dust";
}

std::string scripts_here(void) {
    const char *home = getenv("HOME");
    return std::string(home ? home : ".") + "/dust/code";
}

void say(const char *title, const std::string &text, bool warn) {
    SDL_ShowSimpleMessageBox(warn ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION, title, text.c_str(), NULL);
}

bool ask(const char *title, const std::string &text, const char *yes) {
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Cancel"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, yes},
    };
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_INFORMATION, NULL, title, text.c_str(), 2, buttons, NULL};
    int hit = 0;
    return SDL_ShowMessageBox(&box, &hit) == 0 && hit == 1;
}

//--- http

size_t to_string(char *data, size_t size, size_t n, void *out) {
    ((std::string *)out)->append(data, size * n);
    return size * n;
}

size_t to_file(char *data, size_t size, size_t n, void *out) {
    return fwrite(data, size, n, (FILE *)out) * size;
}

std::string escaped(CURL *c, const std::string &path) { // each part, keeping the slashes
    std::string out;
    size_t at = 0;
    while (at <= path.size()) {
        size_t slash = path.find('/', at);
        if (slash == std::string::npos) slash = path.size();
        char *e = curl_easy_escape(c, path.c_str() + at, (int)(slash - at));
        out += e;
        curl_free(e);
        if (slash < path.size()) out += '/';
        at = slash + 1;
    }
    return out;
}

// GET (into *body, or into file), PUT (from file, or empty with ?kind=directory) or POST. the
// HTTP status, 0 when nobody answered
long request(const char *method, const std::string &url, std::string *body, FILE *file, long timeout_s = 20) {
    CURL *c = curl_easy_init();
    if (!c) return 0;
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    std::string ignored;
    if (!strcmp(method, "PUT")) {
        curl_easy_setopt(c, CURLOPT_UPLOAD, 1L);
        if (file) {
            struct stat st;
            curl_easy_setopt(c, CURLOPT_READDATA, file);
            if (fstat(fileno(file), &st) == 0) curl_easy_setopt(c, CURLOPT_INFILESIZE_LARGE, (curl_off_t)st.st_size);
        } else {
            curl_easy_setopt(c, CURLOPT_INFILESIZE, 0L);
        }
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, to_string);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &ignored);
    } else {
        if (!strcmp(method, "POST")) curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, file ? to_file : to_string);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, file ? (void *)file : (void *)(body ? body : &ignored));
    }
    long status = 0;
    if (curl_easy_perform(c) == CURLE_OK) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    return status;
}

std::string url_of(const std::string &dust_path) {
    CURL *c = curl_easy_init();
    std::string u = base_url() + "/" + escaped(c, dust_path);
    curl_easy_cleanup(c);
    return u;
}

//--- maiden's listings: {"path": ..., "entries": [{"name": ..., "url": ..., "children": []}, ...]}

struct entry {
    std::string name;
    bool folder;
};

// a JSON string at *p (on its opening quote); *p ends after the closing one
std::string json_string(const char *&p) {
    std::string s;
    if (*p != '"') return s;
    for (p++; *p && *p != '"'; p++) {
        if (*p != '\\') {
            s += *p;
            continue;
        }
        p++;
        switch (*p) {
        case 'n': s += '\n'; break;
        case 't': s += '\t'; break;
        case 'u': { // \uXXXX as UTF-8 (no surrogate pairs: names here are plain)
            unsigned v = (unsigned)strtoul(std::string(p + 1, 4).c_str(), NULL, 16);
            p += 4;
            if (v < 0x80) s += (char)v;
            else if (v < 0x800) s += (char)(0xc0 | v >> 6), s += (char)(0x80 | (v & 63));
            else s += (char)(0xe0 | v >> 12), s += (char)(0x80 | ((v >> 6) & 63)), s += (char)(0x80 | (v & 63));
            break;
        }
        case 0: return s;
        default: s += *p;
        }
    }
    if (*p == '"') p++;
    return s;
}

bool listing(const std::string &json, std::vector<entry> *out) {
    const char *p = strstr(json.c_str(), "\"entries\"");
    if (!p || !(p = strchr(p, '['))) return false;
    p++;
    int depth = 0;
    entry e{"", false};
    while (*p) {
        if (*p == '"') {
            std::string key = json_string(p);
            while (*p == ' ' || *p == ':') p++;
            if (depth == 1 && key == "name" && *p == '"') e.name = json_string(p);
            else if (depth == 1 && key == "children") e.folder = true;
            else if (*p == '"') json_string(p); // a value we do not need
            continue;
        }
        if (*p == '{' || *p == '[') {
            if (*p == '[' && depth == 0) break; // (an array outside an entry: none expected)
            depth++;
        } else if (*p == '}' || *p == ']') {
            if (depth == 0) break; // the end of entries
            if (--depth == 0 && *p == '}') {
                if (!e.name.empty()) out->push_back(e);
                e = entry{"", false};
            }
        }
        p++;
    }
    return true;
}

bool list_remote(const std::string &dust_path, std::vector<entry> *out, long *status) {
    std::string body;
    *status = request("GET", url_of(dust_path), &body, NULL);
    return *status == 200 && listing(body, out);
}

//--- copying

// a local folder up: folders first, then the files. counts files, -1 on a failure
int upload(const std::string &local, const std::string &remote) {
    if (request("PUT", url_of(remote) + "?kind=directory", NULL, NULL) / 100 != 2) return -1;
    DIR *d = opendir(local.c_str());
    if (!d) return -1;
    int files = 0;
    struct dirent *de;
    while (files >= 0 && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..") || !strcmp(de->d_name, ".git")) continue;
        const std::string from = local + "/" + de->d_name, to = remote + "/" + de->d_name;
        struct stat st;
        if (stat(from.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            int n = upload(from, to);
            files = n < 0 ? -1 : files + n;
        } else if (S_ISREG(st.st_mode)) {
            FILE *f = fopen(from.c_str(), "rb");
            if (!f) continue;
            const long status = request("PUT", url_of(to), NULL, f, 120);
            fclose(f);
            files = status / 100 == 2 ? files + 1 : -1;
        }
    }
    closedir(d);
    return files;
}

// a folder on the norns down, the same way
int download(const std::string &remote, const std::string &local) {
    std::vector<entry> list;
    long status;
    if (!list_remote(remote, &list, &status)) return -1;
    mkdir(local.c_str(), 0755);
    int files = 0;
    for (const entry &e : list) {
        const std::string from = remote + "/" + e.name, to = local + "/" + e.name;
        if (e.folder) {
            int n = download(from, to);
            if (n < 0) return -1;
            files += n;
            continue;
        }
        const std::string part = to + ".part";
        FILE *f = fopen(part.c_str(), "wb");
        if (!f) return -1;
        status = request("GET", url_of(from), NULL, f, 120);
        fclose(f);
        if (status != 200 || rename(part.c_str(), to.c_str()) != 0) {
            unlink(part.c_str());
            return -1;
        }
        files++;
    }
    return files;
}

std::string name_of(const std::string &folder) {
    size_t slash = folder.find_last_of('/');
    return slash == std::string::npos ? folder : folder.substr(slash + 1);
}

void *send_run(void *arg) {
    std::string folder = (char *)arg;
    free(arg);
    const char *title = "Send to norns";
    const std::string name = name_of(folder), remote = "code/" + name;
    std::vector<entry> there;
    long status;
    if (!list_remote("code", &there, &status)) {
        say(title, status ? "The norns' maiden did not list its scripts (HTTP " + std::to_string(status) + ")."
                          : "Could not reach the norns. Check that it is switched on and on the same network.",
            true);
    } else {
        bool exists = false;
        for (const entry &e : there) exists = exists || e.name == name;
        if (!exists || ask(title, name + " is on the norns already. Replace its files with these?", "Replace")) {
            const int files = upload(folder, remote);
            if (files < 0) say(title, "Not all of " + name + " could be copied to the norns.", true);
            else say(title, name + " is on the norns now (" + std::to_string(files) + " files).", false);
        }
    }
    busy = false;
    return NULL;
}

void *get_run(void *arg) {
    std::string name = (char *)arg;
    free(arg);
    const char *title = "Get from norns";
    const std::string local = scripts_here() + "/" + name;
    struct stat st;
    if (stat(local.c_str(), &st) != 0 || ask(title, name + " is here already. Replace its files?", "Replace")) {
        const int files = download("code/" + name, local);
        if (files < 0) say(title, "Not all of " + name + " came over from the norns.", true);
        else say(title, name + " is in dust/code now (" + std::to_string(files) + " files).", false);
    }
    busy = false;
    return NULL;
}

void *install_run(void *arg) {
    std::string link = (char *)arg;
    free(arg);
    const char *title = "Install a script";
    CURL *c = curl_easy_init();
    char *e = curl_easy_escape(c, link.c_str(), (int)link.size());
    const std::string url = std::string("http://127.0.0.1:5000/api/v1/project/install?url=") + e;
    curl_free(e);
    curl_easy_cleanup(c);
    std::string body;
    const long status = request("POST", url, &body, NULL, 600); // a large script takes its time
    if (status == 0) say(title, "maiden did not answer, so nothing was installed.", true);
    else if (status / 100 != 2) say(title, "Could not install " + link + ".\n\n" + body.substr(0, 400), true);
    else say(title, "Installed. Find it under SELECT.", false);
    busy = false;
    return NULL;
}

bool start(void *(*run)(void *), const std::string &arg) {
    if (busy.exchange(true)) {
        say("Noodles", "A copy is still going on.", false);
        return false;
    }
    pthread_t t;
    if (pthread_create(&t, NULL, run, strdup(arg.c_str())) != 0) {
        busy = false;
        return false;
    }
    pthread_detach(t);
    return true;
}

// the link in what was copied: from "https://" to the next space or end of line
std::string link_in(const char *text) {
    const char *at = text ? strstr(text, "https://") : NULL;
    if (!at) return "";
    size_t n = strcspn(at, " \t\r\n");
    return std::string(at, n);
}

} // namespace

extern "C" void send_script(const char *folder) {
    if (!folder || !*folder) {
        say("Send to norns", "No script is loaded.", false);
        return;
    }
    const std::string path = folder[0] == '/' ? folder : scripts_here() + "/" + folder;
    start(send_run, path);
}

void get_script(SDL_Window *win, double scale) {
    std::vector<entry> list;
    long status;
    if (!list_remote("code", &list, &status)) {
        say("Get from norns",
            status ? "The norns' maiden did not list its scripts." : "Could not reach the norns. Check that it is switched on and on the same network.",
            true);
        return;
    }
    menu_t *menu = menu_new();
    menu_add(menu, "Get a script from norns", 0, MENU_TITLE);
    menu_separator(menu);
    std::vector<std::string> names;
    for (const entry &e : list)
        if (e.folder) names.push_back(e.name);
    for (size_t i = 0; i < names.size(); i++) menu_add(menu, names[i].c_str(), 1 + (int)i, 0);
    if (names.empty()) menu_add(menu, "No scripts there", 0, MENU_DISABLED);
    window_menu_show_here(win, menu, scale, [names](int picked) {
        if (picked >= 1 && (size_t)picked <= names.size()) start(get_run, names[picked - 1]);
    });
}

void install_script(SDL_Window *win, double scale) {
    char *clip = SDL_GetClipboardText();
    const std::string link = link_in(clip);
    SDL_free(clip);
    if (link.empty()) {
        say("Install a script", "Copy the script's link first (or maiden's \";install https://...\" line), then choose this again.", false);
        return;
    }
    menu_t *menu = menu_new();
    menu_add(menu, "Install the script from the link copied?", 0, MENU_TITLE);
    menu_add(menu, link.c_str(), 0, MENU_DISABLED);
    menu_separator(menu);
    menu_add(menu, "Install", 1, 0);
    menu_add(menu, "Cancel", 2, 0);
    window_menu_show_here(win, menu, scale, [link](int picked) {
        if (picked == 1) start(install_run, link);
    });
}
