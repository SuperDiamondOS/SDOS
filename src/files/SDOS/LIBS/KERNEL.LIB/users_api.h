#ifndef SDOS_USERS_API_H
#define SDOS_USERS_API_H
#define USER_CURRENT 1U
#define USER_LIST 2U
#define USER_PROCESS 3U
#define USER_LOGIN 4U
#define USER_RESETPASSWD 5U
#define USER_CREATE 6U
#define USER_DELETE 7U
#define USER_GROUP_ADD 8U
#define USER_GROUP_REMOVE 9U
#define USER_GROUP_LIST 10U
#define USER_SET_HOME 11U
#define USER_AUTHENTICATE 12U
#define USER_SETUP 13U
#define USER_RUN_AS 14U
#define USER_CREATE_SERVICE 15U
#define USER_SETUP_BATCH 16U
#define USER_SETUP_MAX_ACCOUNTS 16
/* App users (AUIDs): not people but programs that belong to somebody. They get numbers from
   USER_APP_FIRST downwards, exist until SDOS restarts, are not in the list of users and cannot
   sign in. A program that runs as one reads /SDOS and the folders given to it, writes only those
   given for writing, and has what its groups (never superadmin) get from permission rules.
   "~" is its data folder. Its ring 0 code comes only from /SDOS.
   These take a struct UserAppRequest, cast to UserRequest and UserInfo, and also return one. */
#define USER_APP_FIRST 0xfffffffeU
#define USER_APP_LAST 0x80000000U
#define USER_APP_CREATE 17U        /* administrators: owner, name, home, grants in; auid out */
#define USER_APP_DELETE 18U        /* administrators: auid in. USER_BUSY while its programs run */
#define USER_APP_LIST 19U          /* index in: the app users of the caller, for administrators all */
#define USER_APP_RUN 20U           /* owner: auid, path, args in; pid out. path: in a folder given only for reading */
#define USER_APP_GROUP_ADD 21U     /* administrators: auid, group in */
#define USER_APP_GROUP_REMOVE 22U
#define USER_RUN_ON 23U            /* administrators: like RUN_AS, on the screen and console of another program (UserLaunchOnRequest) */
/* Permission rules of a file or folder, kept in /__sdos_vol__/perms of its volume. Administrators
   only (UserPermissionRequest). GET: the rule number index of exactly this path, USER_NOT_FOUND after the last. */
#define USER_PERMISSION_GET 24U
#define USER_PERMISSION_SET 25U    /* replaces the rule for this kind and id; all three -1: removes it */
/* AppOS mode (UserAppModeRequest): only programs in /SDOS, /data/programs, the folders of _system and
   root and USER_APP_FOLDER run. An administrator turns it on, a restart of SDOS ends it. */
#define USER_APP_MODE 26U
#define USER_APP_FOLDER "/data/sdosappbox/apps"
#define USER_APP_GRANTS 4
#define USER_OK 0
#define USER_DENIED -1
#define USER_INVALID -2
#define USER_NOT_FOUND -3
#define USER_EXISTS -4
#define USER_IO_ERROR -5
#define USER_BUSY -6
#define USER_LIMIT -7
/* Group operations: empty name creates/removes a group; otherwise membership. */
struct UserRequest {unsigned int index;int pid;char name[32],password[128],group[32];};
struct UserInfo {unsigned int uid,superadmin,locked;char name[32],home[64],groups[512];};
/* New operations use size-tagged requests without enlarging the original ABI.
   Cast these to UserRequest at user_control. RUN_AS returns UserLaunchResult. */
struct UserHomeRequest {struct UserRequest user;unsigned int size;char home[64];};
struct UserSetupRequest {unsigned int size;char name[32],password[128],root_password[128];};
/* Initial locked-root setup only. Heap-allocate and wipe the caller's passwords
   after every outcome; the kernel snapshots and wipes its own copy. */
struct UserSetupAccount {char username[32],password[128];};
struct UserSetupBatch {unsigned int size,count;char root_password[128];struct UserSetupAccount accounts[USER_SETUP_MAX_ACCOUNTS];};
struct UserLaunchRequest {unsigned int size,uid;char path[256],args[256];};
struct UserLaunchResult {unsigned int size;int pid;unsigned int uid;};
struct UserAppGrant {unsigned int write;char path[256];};
struct UserAppRequest {
    unsigned int size,auid,owner,index;int pid;
    char name[32],group[32],home[256];struct UserAppGrant grants[USER_APP_GRANTS];
    char path[256],args[256];
};
struct UserLaunchOnRequest {unsigned int size,uid;int pid;char path[256],args[256];};
/* kind 0: everyone, 1: the user id, 2: the group id. 1: allowed, 0: refused, -1: says nothing.
   ring0: to run this program or load this library if it is ring 0 code. */
struct UserPermissionRequest {unsigned int size,index,kind,id;int read,write,ring0;char path[512];};
/* on: 1 turns it on, 0 only asks. on out: whether it is; allowed out: path may run now. */
struct UserAppModeRequest {unsigned int size,on,ring0,allowed;char path[512];};
#endif
