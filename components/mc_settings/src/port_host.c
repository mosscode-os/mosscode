/* In-memory settings store for host builds and tests. */
#include <stdlib.h>
#include <string.h>

#include "mc_lock.h"
#include "mc_settings_port.h"

typedef struct item {
    struct item *next;
    char ns[MC_SETTINGS_NS_LEN];
    char key[MC_SETTINGS_KEY_MAX + 1];
    size_t len;
    unsigned char data[];
} item_t;

static mc_lock_t s_lock = MC_LOCK_INIT;
static item_t *s_items;

/* Host fault injection for the Mesh identity persistence tests. */
static int s_fail_identity_get, s_fail_identity_set;
void mc_settings_test_fail_identity(bool get, bool set)
{
    __atomic_store_n(&s_fail_identity_get, get, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_fail_identity_set, set, __ATOMIC_SEQ_CST);
}

/* Caller holds s_lock. Returns the link that points to the item, or NULL. */
static item_t **find(const char *ns, const char *key)
{
    for (item_t **pp = &s_items; *pp; pp = &(*pp)->next) {
        if (strcmp((*pp)->ns, ns) == 0 && strcmp((*pp)->key, key) == 0) {
            return pp;
        }
    }
    return NULL;
}

mc_err_t mc_settings_port_init(void)
{
    return MC_OK;
}

mc_err_t mc_settings_port_get(const char *ns, const char *key, void *buf, size_t *len)
{
    if (strcmp(key, "identity") == 0 && __atomic_exchange_n(&s_fail_identity_get, 0, __ATOMIC_SEQ_CST)) {
        return MC_ERR_IO;
    }
    mc_err_t err = MC_OK;
    mc_lock(&s_lock);
    item_t **pp = find(ns, key);
    if (!pp) {
        err = MC_ERR_NOT_FOUND;
    } else if (!buf) {
        *len = (*pp)->len;
    } else if (*len < (*pp)->len) {
        *len = (*pp)->len;
        err = MC_ERR_BUF_TOO_SMALL;
    } else {
        memcpy(buf, (*pp)->data, (*pp)->len);
        *len = (*pp)->len;
    }
    mc_unlock(&s_lock);
    return err;
}

mc_err_t mc_settings_port_set(const char *ns, const char *key, const void *buf, size_t len)
{
    if (strcmp(key, "identity") == 0 && __atomic_exchange_n(&s_fail_identity_set, 0, __ATOMIC_SEQ_CST)) {
        return MC_ERR_IO;
    }
    item_t *it = malloc(sizeof(*it) + len);
    if (!it) {
        return MC_ERR_NO_MEM;
    }
    memset(it, 0, sizeof(*it));
    strncpy(it->ns, ns, sizeof(it->ns) - 1);
    strncpy(it->key, key, sizeof(it->key) - 1);
    it->len = len;
    memcpy(it->data, buf, len);

    item_t *old = NULL;
    mc_lock(&s_lock);
    item_t **pp = find(ns, key);
    if (pp) {
        old = *pp;
        it->next = old->next;
        *pp = it;
    } else {
        it->next = s_items;
        s_items = it;
    }
    mc_unlock(&s_lock);
    free(old);
    return MC_OK;
}

mc_err_t mc_settings_port_erase(const char *ns, const char *key)
{
    item_t *old = NULL;
    mc_lock(&s_lock);
    item_t **pp = find(ns, key);
    if (pp) {
        old = *pp;
        *pp = old->next;
    }
    mc_unlock(&s_lock);
    free(old);
    return old ? MC_OK : MC_ERR_NOT_FOUND;
}

mc_err_t mc_settings_port_erase_all(const char *ns)
{
    item_t *gone = NULL;
    mc_lock(&s_lock);
    for (item_t **pp = &s_items; *pp;) {
        if (strcmp((*pp)->ns, ns) == 0) {
            item_t *it = *pp;
            *pp = it->next;
            it->next = gone;
            gone = it;
        } else {
            pp = &(*pp)->next;
        }
    }
    mc_unlock(&s_lock);
    while (gone) {
        item_t *next = gone->next;
        free(gone);
        gone = next;
    }
    return MC_OK;
}
