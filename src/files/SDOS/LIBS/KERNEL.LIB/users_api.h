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
#endif
