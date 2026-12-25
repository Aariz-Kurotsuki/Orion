#ifndef ATLAS_MONITOR_MESH_H
#define ATLAS_MONITOR_MESH_H

#include <stdbool.h>
#include <stddef.h>

/* Passive, read-only view of sibling ATLAS constellation nodes read from
 * their contract-v1 status.json files. Nothing is polled or spawned. */

typedef enum {
    MON_MESH_TERMINAL = 0,
    MON_MESH_ATEX,
    MON_MESH_ATFIND,
    MON_MESH_EDIT,
    MON_MESH_DISK,
    MON_MESH_COUNT
} MonMeshKind;

typedef struct {
    bool present;
    long pid;
    long updated;
    char version[32];
    char path[512];
    char theme[32];
    char branch[128];
    char lang[32];
    unsigned long long entries;
    unsigned long long disk;
} MonMeshNode;

typedef struct {
    MonMeshNode node[MON_MESH_COUNT];
} MonMesh;

const char *mon_mesh_node_id(MonMeshKind kind);
const char *mon_mesh_node_label(MonMeshKind kind);
char *mon_mesh_cache_root(void);
void mon_mesh_load(MonMesh *mesh);
void mon_mesh_load_root(MonMesh *mesh, const char *cache_root);
char *mon_mesh_summary(const MonMesh *mesh);
char *mon_mesh_details(const MonMesh *mesh);
char *mon_mesh_json(const MonMesh *mesh);
int mon_mesh_print(bool json);

#endif
