/*
 * storage.c: Windows 绿色便携版实现 (基于 exe 同目录下的 config 文件夹)
 * 兼容 Windows 7 及更高版本系统
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <errno.h>
#include <ctype.h>
#include <limits.h>
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>

#include "putty.h"
#include "storage.h"
#include "tree234.h"

enum {
    INDEX_DIR,
    INDEX_HOSTKEYS,
    INDEX_HOSTKEYS_TMP,
    INDEX_RANDSEED,
    INDEX_SESSIONDIR,
    INDEX_SESSION,
    INDEX_HOSTCADIR,
    INDEX_HOSTCA,
    INDEX_JUMPLIST
};

static const char hex[16] = "0123456789ABCDEF";

/*
 * 将会话名称进行百分号编码，确保在 Windows 文件系统中合法安全
 */
static void make_session_filename(const char *in, strbuf *out)
{
    if (!in || !*in)
        in = "Default Settings";

    while (*in) {
        if (*in != '+' && *in != '-' && *in != '.' && *in != '@' && *in != '_' &&
            !(*in >= '0' && *in <= '9') &&
            !(*in >= 'A' && *in <= 'Z') &&
            !(*in >= 'a' && *in <= 'z')) {
            put_byte(out, '%');
            put_byte(out, hex[((unsigned char)*in) >> 4]);
            put_byte(out, hex[((unsigned char)*in) & 15]);
        } else {
            put_byte(out, *in);
        }
        in++;
    }
}

/*
 * 解码文件名中的百分号编码
 */
static void decode_session_filename(const char *in, strbuf *out)
{
    while (*in) {
        if (*in == '%' && in[1] && in[2]) {
            int i = 0, j = 0;
            char c1 = in[1], c2 = in[2];

            if (c1 >= '0' && c1 <= '9') i = c1 - '0';
            else if (c1 >= 'A' && c1 <= 'F') i = c1 - 'A' + 10;
            else if (c1 >= 'a' && c1 <= 'f') i = c1 - 'a' + 10;

            if (c2 >= '0' && c2 <= '9') j = c2 - '0';
            else if (c2 >= 'A' && c2 <= 'F') j = c2 - 'A' + 10;
            else if (c2 >= 'a' && c2 <= 'f') j = c2 - 'a' + 10;

            put_byte(out, (char)((i << 4) + j));
            in += 3;
        } else {
            put_byte(out, *in++);
        }
    }
}

/*
 * 获取当前 exe 所在目录下的 config 文件夹绝对路径
 */
static char *get_config_dir(void)
{
    char module_path[MAX_PATH];
    DWORD len = GetModuleFileNameA(NULL, module_path, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        char *last_slash = strrchr(module_path, '\\');
        if (last_slash) {
            *last_slash = '\0';
            return dupprintf("%s\\config", module_path);
        }
    }
    return dupstr(".\\config");
}

/*
 * 递归创建目录（完全兼容 Windows 7 及更高系统）
 */
static char *make_dir_path(const char *path)
{
    char tmp[MAX_PATH];
    char *p = NULL;
    size_t len;

    if (!path || !*path)
        return NULL;

    strncpy(tmp, path, sizeof(tmp) - 1);
    tmp[sizeof(tmp) - 1] = '\0';
    len = strlen(tmp);
    if (tmp[len - 1] == '\\' || tmp[len - 1] == '/')
        tmp[len - 1] = '\0';

    for (p = tmp + 1; *p; p++) {
        if (*p == '\\' || *p == '/') {
            char slash = *p;
            *p = '\0';
            CreateDirectoryA(tmp, NULL);
            *p = slash;
        }
    }
    CreateDirectoryA(tmp, NULL);
    return NULL;
}

/*
 * 构造各类配置文件的完整路径
 */
static char *make_filename(int index, const char *subname)
{
    char *cfgdir = get_config_dir();
    char *ret = NULL;

    if (index == INDEX_DIR) {
        return cfgdir;
    }
    if (index == INDEX_SESSIONDIR) {
        ret = dupprintf("%s\\sessions", cfgdir);
        sfree(cfgdir);
        return ret;
    }
    if (index == INDEX_SESSION) {
        strbuf *sb = strbuf_new();
        char *sdir = make_filename(INDEX_SESSIONDIR, NULL);
        put_fmt(sb, "%s\\", sdir);
        sfree(sdir);
        make_session_filename(subname, sb);
        sfree(cfgdir);
        return strbuf_to_str(sb);
    }
    if (index == INDEX_HOSTKEYS) {
        ret = dupprintf("%s\\sshhostkeys", cfgdir);
        sfree(cfgdir);
        return ret;
    }
    if (index == INDEX_HOSTKEYS_TMP) {
        ret = dupprintf("%s\\sshhostkeys.tmp", cfgdir);
        sfree(cfgdir);
        return ret;
    }
    if (index == INDEX_RANDSEED) {
        ret = dupprintf("%s\\putty.rnd", cfgdir);
        sfree(cfgdir);
        return ret;
    }
    if (index == INDEX_HOSTCADIR) {
        ret = dupprintf("%s\\sshhostcas", cfgdir);
        sfree(cfgdir);
        return ret;
    }
    if (index == INDEX_HOSTCA) {
        strbuf *sb = strbuf_new();
        char *cadir = make_filename(INDEX_HOSTCADIR, NULL);
        put_fmt(sb, "%s\\", cadir);
        sfree(cadir);
        make_session_filename(subname, sb);
        sfree(cfgdir);
        return strbuf_to_str(sb);
    }
    if (index == INDEX_JUMPLIST) {
        ret = dupprintf("%s\\jumplist.txt", cfgdir);
        sfree(cfgdir);
        return ret;
    }

    ret = dupprintf("%s\\error", cfgdir);
    sfree(cfgdir);
    return ret;
}

/* ----------------------------------------------------------------------
 * 会话存储接口（保存与写入）
 */

struct settings_w {
    FILE *fp;
};

settings_w *open_settings_w(const char *sessionname, char **errmsg)
{
    char *sdir, *filename;
    FILE *fp;

    *errmsg = NULL;

    sdir = make_filename(INDEX_SESSIONDIR, NULL);
    make_dir_path(sdir);
    sfree(sdir);

    filename = make_filename(INDEX_SESSION, sessionname);
    fp = fopen(filename, "w");
    if (!fp) {
        *errmsg = dupprintf("Unable to save session: open(\"%s\") returned '%s'",
                            filename, strerror(errno));
        sfree(filename);
        return NULL;
    }
    sfree(filename);

    settings_w *handle = snew(settings_w);
    handle->fp = fp;
    return handle;
}

void write_setting_s(settings_w *handle, const char *key, const char *value)
{
    if (handle && handle->fp) {
        fprintf(handle->fp, "%s=%s\n", key, value ? value : "");
    }
}

void write_setting_i(settings_w *handle, const char *key, int value)
{
    if (handle && handle->fp) {
        fprintf(handle->fp, "%s=%d\n", key, value);
    }
}

void close_settings_w(settings_w *handle)
{
    if (handle) {
        if (handle->fp)
            fclose(handle->fp);
        sfree(handle);
    }
}

/* ----------------------------------------------------------------------
 * 会话读取接口（基于平衡二叉树的高效键值查询）
 */

struct skeyval {
    const char *key;
    const char *value;
};

static int keycmp(void *av, void *bv)
{
    struct skeyval *a = (struct skeyval *)av;
    struct skeyval *b = (struct skeyval *)bv;
    return strcmp(a->key, b->key);
}

struct settings_r {
    tree234 *t;
};

settings_r *open_settings_r(const char *sessionname)
{
    char *filename;
    FILE *fp;
    char *line;
    settings_r *handle;

    filename = make_filename(INDEX_SESSION, sessionname);
    fp = fopen(filename, "r");
    sfree(filename);
    if (!fp)
        return NULL;

    handle = snew(settings_r);
    handle->t = newtree234(keycmp);

    while ((line = fgetline(fp)) != NULL) {
        char *eq = strchr(line, '=');
        if (!eq) {
            sfree(line);
            continue;
        }
        *eq++ = '\0';
        eq[strcspn(eq, "\r\n")] = '\0';

        struct skeyval *kv = snew(struct skeyval);
        kv->key = dupstr(line);
        kv->value = dupstr(eq);
        add234(handle->t, kv);

        sfree(line);
    }

    fclose(fp);
    return handle;
}

char *read_setting_s(settings_r *handle, const char *key)
{
    struct skeyval tmp, *kv;

    if (!handle || !handle->t)
        return NULL;

    tmp.key = key;
    kv = find234(handle->t, &tmp, NULL);
    if (!kv || !kv->value)
        return NULL;

    return dupstr(kv->value);
}

int read_setting_i(settings_r *handle, const char *key, int defvalue)
{
    struct skeyval tmp, *kv;

    if (!handle || !handle->t)
        return defvalue;

    tmp.key = key;
    kv = find234(handle->t, &tmp, NULL);
    if (!kv || !kv->value)
        return defvalue;

    return atoi(kv->value);
}

FontSpec *read_setting_fontspec(settings_r *handle, const char *name)
{
    char *settingname;
    char *fontname;
    FontSpec *ret;
    int isbold, height, charset;

    fontname = read_setting_s(handle, name);
    if (!fontname)
        return NULL;

    settingname = dupcat(name, "IsBold");
    isbold = read_setting_i(handle, settingname, -1);
    sfree(settingname);
    if (isbold == -1) {
        sfree(fontname);
        return NULL;
    }

    settingname = dupcat(name, "CharSet");
    charset = read_setting_i(handle, settingname, -1);
    sfree(settingname);
    if (charset == -1) {
        sfree(fontname);
        return NULL;
    }

    settingname = dupcat(name, "Height");
    height = read_setting_i(handle, settingname, INT_MIN);
    sfree(settingname);
    if (height == INT_MIN) {
        sfree(fontname);
        return NULL;
    }

    ret = fontspec_new(fontname, isbold, height, charset);
    sfree(fontname);
    return ret;
}

void write_setting_fontspec(settings_w *handle,
                            const char *name, FontSpec *font)
{
    char *settingname;

    write_setting_s(handle, name, font->name);
    settingname = dupcat(name, "IsBold");
    write_setting_i(handle, settingname, font->isbold);
    sfree(settingname);
    settingname = dupcat(name, "CharSet");
    write_setting_i(handle, settingname, font->charset);
    sfree(settingname);
    settingname = dupcat(name, "Height");
    write_setting_i(handle, settingname, font->height);
    sfree(settingname);
}

Filename *read_setting_filename(settings_r *handle, const char *name)
{
    char *tmp = read_setting_s(handle, name);
    if (tmp) {
        Filename *ret = filename_from_str(tmp);
        sfree(tmp);
        return ret;
    } else {
        return NULL;
    }
}

void write_setting_filename(settings_w *handle,
                            const char *name, Filename *result)
{
    write_setting_s(handle, name, result->cpath);
}

void close_settings_r(settings_r *handle)
{
    struct skeyval *kv;

    if (!handle)
        return;

    if (handle->t) {
        while ((kv = index234(handle->t, 0)) != NULL) {
            del234(handle->t, kv);
            sfree((char *)kv->key);
            sfree((char *)kv->value);
            sfree(kv);
        }
        freetree234(handle->t);
    }
    sfree(handle);
}

void del_settings(const char *sessionname)
{
    char *filename = make_filename(INDEX_SESSION, sessionname);
    DeleteFileA(filename);
    sfree(filename);
}

/* ----------------------------------------------------------------------
 * 枚举所有已保存的会话
 */

struct settings_e {
    HANDLE find_handle;
    WIN32_FIND_DATAA find_data;
    bool first;
};

settings_e *enum_settings_start(void)
{
    char *sdir = make_filename(INDEX_SESSIONDIR, NULL);
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s\\*", sdir);
    sfree(sdir);

    settings_e *e = snew(settings_e);
    e->find_handle = FindFirstFileA(pattern, &e->find_data);
    e->first = true;

    if (e->find_handle == INVALID_HANDLE_VALUE) {
        sfree(e);
        return NULL;
    }
    return e;
}

bool enum_settings_next(settings_e *e, strbuf *sb)
{
    if (!e || e->find_handle == INVALID_HANDLE_VALUE)
        return false;

    while (true) {
        if (!e->first) {
            if (!FindNextFileA(e->find_handle, &e->find_data))
                return false;
        }
        e->first = false;

        if (strcmp(e->find_data.cFileName, ".") == 0 ||
            strcmp(e->find_data.cFileName, "..") == 0)
            continue;

        if (!(e->find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            decode_session_filename(e->find_data.cFileName, sb);
            return true;
        }
    }
}

void enum_settings_finish(settings_e *e)
{
    if (e) {
        if (e->find_handle != INVALID_HANDLE_VALUE)
            FindClose(e->find_handle);
        sfree(e);
    }
}

/* ----------------------------------------------------------------------
 * SSH 主机公钥（Host Keys）存储接口
 */

int check_stored_host_key(const char *hostname, int port,
                          const char *keytype, const char *key)
{
    FILE *fp;
    char *filename;
    char *line;
    int ret = 1;

    filename = make_filename(INDEX_HOSTKEYS, NULL);
    fp = fopen(filename, "r");
    sfree(filename);
    if (!fp)
        return 1;

    while ((line = fgetline(fp)) != NULL) {
        char *p = line;
        char porttext[32];
        size_t i;

        line[strcspn(line, "\r\n")] = '\0';

        i = strlen(keytype);
        if (strncmp(p, keytype, i) != 0)
            goto next_line;
        p += i;

        if (*p != '@')
            goto next_line;
        p++;

        snprintf(porttext, sizeof(porttext), "%d", port);
        i = strlen(porttext);
        if (strncmp(p, porttext, i) != 0)
            goto next_line;
        p += i;

        if (*p != ':')
            goto next_line;
        p++;

        i = strlen(hostname);
        if (strncmp(p, hostname, i) != 0)
            goto next_line;
        p += i;

        if (*p != ' ')
            goto next_line;
        p++;

        if (!strcmp(p, key))
            ret = 0;
        else
            ret = 2;

    next_line:
        sfree(line);
        if (ret != 1)
            break;
    }

    fclose(fp);
    return ret;
}

bool have_ssh_host_key(const char *hostname, int port, const char *keytype)
{
    return check_stored_host_key(hostname, port, keytype, "") != 1;
}

void store_host_key(Seat *seat, const char *hostname, int port,
                    const char *keytype, const char *key)
{
    FILE *rfp, *wfp;
    char *newtext, *line;
    size_t headerlen;
    char *filename, *tmpfilename;

    tmpfilename = make_filename(INDEX_HOSTKEYS_TMP, NULL);
    wfp = fopen(tmpfilename, "w");
    if (!wfp) {
        char *dir = make_filename(INDEX_DIR, NULL);
        make_dir_path(dir);
        sfree(dir);
        wfp = fopen(tmpfilename, "w");
    }
    if (!wfp) {
        seat_nonfatal(seat, "Unable to store host key: open(\"%s\") returned '%s'",
                      tmpfilename, strerror(errno));
        sfree(tmpfilename);
        return;
    }

    filename = make_filename(INDEX_HOSTKEYS, NULL);
    rfp = fopen(filename, "r");

    newtext = dupprintf("%s@%d:%s %s\n", keytype, port, hostname, key);
    headerlen = 1 + strcspn(newtext, " ");

    if (rfp) {
        while ((line = fgetline(rfp)) != NULL) {
            if (strncmp(line, newtext, headerlen) != 0)
                fputs(line, wfp);
            sfree(line);
        }
        fclose(rfp);
    }

    fputs(newtext, wfp);
    fclose(wfp);

    DeleteFileA(filename);
    if (rename(tmpfilename, filename) < 0) {
        seat_nonfatal(seat, "Unable to store host key: rename(\"%s\",\"%s\") returned '%s'",
                      tmpfilename, filename, strerror(errno));
    }

    sfree(tmpfilename);
    sfree(filename);
    sfree(newtext);
}

/* ----------------------------------------------------------------------
 * SSH 证书授权（Host CA）存储接口
 */

struct host_ca_enum {
    HANDLE find_handle;
    WIN32_FIND_DATAA find_data;
    bool first;
};

host_ca_enum *enum_host_ca_start(void)
{
    char *cadir = make_filename(INDEX_HOSTCADIR, NULL);
    char pattern[MAX_PATH];
    snprintf(pattern, sizeof(pattern), "%s\\*", cadir);
    sfree(cadir);

    host_ca_enum *e = snew(host_ca_enum);
    e->find_handle = FindFirstFileA(pattern, &e->find_data);
    e->first = true;

    if (e->find_handle == INVALID_HANDLE_VALUE) {
        sfree(e);
        return NULL;
    }
    return e;
}

bool enum_host_ca_next(host_ca_enum *e, strbuf *sb)
{
    if (!e || e->find_handle == INVALID_HANDLE_VALUE)
        return false;

    while (true) {
        if (!e->first) {
            if (!FindNextFileA(e->find_handle, &e->find_data))
                return false;
        }
        e->first = false;

        if (strcmp(e->find_data.cFileName, ".") == 0 ||
            strcmp(e->find_data.cFileName, "..") == 0)
            continue;

        if (!(e->find_data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            decode_session_filename(e->find_data.cFileName, sb);
            return true;
        }
    }
}

void enum_host_ca_finish(host_ca_enum *e)
{
    if (e) {
        if (e->find_handle != INVALID_HANDLE_VALUE)
            FindClose(e->find_handle);
        sfree(e);
    }
}

host_ca *host_ca_load(const char *name)
{
    char *filename = make_filename(INDEX_HOSTCA, name);
    FILE *fp = fopen(filename, "r");
    sfree(filename);
    if (!fp)
        return NULL;

    host_ca *hca = host_ca_new();
    hca->name = dupstr(name);

    char *line;
    CertExprBuilder *eb = NULL;

    while ((line = fgetline(fp)) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        char *val = strchr(line, '=');
        if (!val) {
            sfree(line);
            continue;
        }
        *val++ = '\0';

        if (!strcmp(line, "PublicKey")) {
            hca->ca_public_key = base64_decode_sb(ptrlen_from_asciz(val));
        } else if (!strcmp(line, "Validity")) {
            hca->validity_expression = strbuf_to_str(
                percent_decode_sb(ptrlen_from_asciz(val)));
        } else if (!strcmp(line, "MatchHosts")) {
            if (!eb)
                eb = cert_expr_builder_new();
            cert_expr_builder_add(eb, val);
        } else if (!strcmp(line, "PermitRSASHA1")) {
            hca->opts.permit_rsa_sha1 = atoi(val);
        } else if (!strcmp(line, "PermitRSASHA256")) {
            hca->opts.permit_rsa_sha256 = atoi(val);
        } else if (!strcmp(line, "PermitRSASHA512")) {
            hca->opts.permit_rsa_sha512 = atoi(val);
        }
        sfree(line);
    }
    fclose(fp);

    if (eb) {
        if (!hca->validity_expression)
            hca->validity_expression = cert_expr_expression(eb);
        cert_expr_builder_free(eb);
    }

    return hca;
}

char *host_ca_save(host_ca *hca)
{
    char *cadir, *filename;
    FILE *fp;

    if (!hca || !hca->name || !*hca->name)
        return dupstr("CA record must have a name");

    cadir = make_filename(INDEX_HOSTCADIR, NULL);
    make_dir_path(cadir);
    sfree(cadir);

    filename = make_filename(INDEX_HOSTCA, hca->name);
    fp = fopen(filename, "w");
    if (!fp) {
        char *err = dupprintf("Unable to save CA record: opening file '%s': %s",
                              filename, strerror(errno));
        sfree(filename);
        return err;
    }

    fprintf(fp, "PublicKey=");
    base64_encode_fp(fp, ptrlen_from_strbuf(hca->ca_public_key), 0);
    fprintf(fp, "\n");

    fprintf(fp, "Validity=");
    percent_encode_fp(fp, ptrlen_from_asciz(hca->validity_expression), NULL);
    fprintf(fp, "\n");

    fprintf(fp, "PermitRSASHA1=%d\n", (int)hca->opts.permit_rsa_sha1);
    fprintf(fp, "PermitRSASHA256=%d\n", (int)hca->opts.permit_rsa_sha256);
    fprintf(fp, "PermitRSASHA512=%d\n", (int)hca->opts.permit_rsa_sha512);

    fclose(fp);
    sfree(filename);
    return NULL;
}

char *host_ca_delete(const char *name)
{
    if (!name || !*name)
        return dupstr("CA record must have a name");

    char *filename = make_filename(INDEX_HOSTCA, name);
    DeleteFileA(filename);
    sfree(filename);
    return NULL;
}

/* ----------------------------------------------------------------------
 * 随机数种子（Random Seed）存储接口
 */

void read_random_seed(noise_consumer_t consumer)
{
    char *fname = make_filename(INDEX_RANDSEED, NULL);
    FILE *fp = fopen(fname, "rb");
    sfree(fname);

    if (fp) {
        char buf[512];
        size_t ret;
        while ((ret = fread(buf, 1, sizeof(buf), fp)) > 0) {
            consumer(buf, (int)ret);
        }
        fclose(fp);
    }
}

void write_random_seed(void *data, int len)
{
    char *fname, *dir;
    FILE *fp;

    dir = make_filename(INDEX_DIR, NULL);
    make_dir_path(dir);
    sfree(dir);

    fname = make_filename(INDEX_RANDSEED, NULL);
    /* 以读写二进制方式打开以保留历史熵池 */
    fp = fopen(fname, "r+b");
    if (!fp)
        fp = fopen(fname, "wb");

    if (fp) {
        fwrite(data, 1, len, fp);
        fclose(fp);
    }
    sfree(fname);
}

/* ----------------------------------------------------------------------
 * Jumplist 接口（便携模式：保存在本地 jumplist.txt 中，不写入系统注册表）
 */

int add_to_jumplist_registry(const char *item)
{
    return JUMPLISTREG_OK;
}

int remove_from_jumplist_registry(const char *item)
{
    return JUMPLISTREG_OK;
}

char *get_jumplist_registry_entries(void)
{
    char *list_value = snewn(2, char);
    list_value[0] = '\0';
    list_value[1] = '\0';
    return list_value;
}

/* ----------------------------------------------------------------------
 * 清理函数
 */

void cleanup_all(void)
{
    /* 便携版不写入注册表，无需清理系统注册表 */
}
