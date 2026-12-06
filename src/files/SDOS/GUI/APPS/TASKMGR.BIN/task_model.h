#ifndef SDOS_TASK_MODEL_H
#define SDOS_TASK_MODEL_H
#include "task_tools.h"
struct TaskRow {
    int pid,ppid,state;char path[PROC_PATH_MAX];
    struct ProcessUsage usage;
    int usage_valid,cpu_valid;u32 cpu_permille;
};
struct TaskModel {
    struct TaskRow *rows,*spare;
    usize capacity,spare_capacity;
    int count,selected,top,confirm_pid,truncated,usage_valid;
    struct SystemUsage usage;
    const char* status;
};
static void task_refresh(struct TaskModel* m,const struct KernelApi* api) {
    struct ProcessInfo p;int found=0;
    struct TaskRow* previous=m->rows;int previous_count=m->count;
    usize previous_capacity=m->capacity;
    m->rows=m->spare;m->capacity=m->spare_capacity;
    m->spare=previous;m->spare_capacity=previous_capacity;
    m->count=0;m->truncated=0;
    for(usize i=0;api->proc_list&&api->proc_list(i,&p)>0;i++) {
        if((usize)m->count==m->capacity){
            usize capacity=m->capacity?m->capacity*2:32;
            if(capacity<m->capacity||capacity>(usize)0x7fffffffU||capacity>(usize)-1/sizeof(*m->rows)||!api->mem_alloc||!api->mem_free){m->truncated=1;break;}
            struct TaskRow* rows=api->mem_alloc(capacity*sizeof(*rows));
            if(!rows){m->truncated=1;break;}
            for(int j=0;j<m->count;j++)rows[j]=m->rows[j];
            if(m->rows)api->mem_free(m->rows);m->rows=rows;m->capacity=capacity;
        }
        struct TaskRow* row=&m->rows[m->count++];
        row->pid=p.pid;row->ppid=p.ppid;row->state=p.state;
        row->cpu_valid=0;row->usage=(struct ProcessUsage){0};
        row->usage_valid=api->proc_usage&&api->proc_usage(p.pid,&row->usage,sizeof(row->usage))==0;
        if(row->usage_valid)for(int j=0;j<previous_count;j++)if(previous[j].usage_valid&&previous[j].pid==p.pid) {
            row->cpu_valid=task_cpu_sample(&previous[j].usage,&row->usage,&row->cpu_permille);break;
        }
        for(usize j=0;j<sizeof(row->path);j++)row->path[j]=p.path[j];
        row->path[sizeof(row->path)-1]=0;
        if(p.pid==m->selected)found=1;
    }
    if(!found){m->selected=m->count?m->rows[0].pid:0;m->confirm_pid=0;}
    m->usage_valid=api->system_usage&&api->system_usage(&m->usage,sizeof(m->usage))==0;
}
static inline void task_model_release(struct TaskModel* m,const struct KernelApi* api){
    if(api->mem_free){if(m->rows)api->mem_free(m->rows);if(m->spare)api->mem_free(m->spare);}
    m->rows=m->spare=0;m->capacity=m->spare_capacity=0;m->count=0;
}
static inline int task_selected_index(const struct TaskModel* m) {
    for(int i=0;i<m->count;i++)if(m->rows[i].pid==m->selected)return i;
    return -1;
}
static inline void task_scroll(struct TaskModel* m,int visible) {
    int i=task_selected_index(m);
    if(i>=0&&i<m->top)m->top=i;
    if(i>=m->top+visible)m->top=i-visible+1;
    int max=m->count-visible;if(max<0)max=0;
    if(m->top>max)m->top=max;
    if(m->top<0)m->top=0;
}
#endif
