#ifndef PAGING_H
#define PAGING_H

int paging_set_app_memory(unsigned int physical_base, unsigned int size);
void paging_init(void);
int paging_prepare_context(int context_id);
void paging_release_context(int context_id);
void paging_switch_context(int context_id);
int paging_get_current_context(void);

#endif
