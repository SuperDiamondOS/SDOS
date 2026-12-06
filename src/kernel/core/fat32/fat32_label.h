#ifndef SDOS_FAT32_LABEL_H
#define SDOS_FAT32_LABEL_H
int fat32_set_volume_label(usize index,const char* label){
    FAT_IO_SCOPE;
    if(index>=g_mount_count||!label)return STORAGE_INVALID;
    /* Boot discovery depends on the system/data labels. */
    if(!index||(int)index==g_data_mount)return STORAGE_BUSY;
    char padded[11];usize length=0;
    for(usize i=0;i<11;i++)padded[i]=' ';
    while(label[length]){
        u8 c=(u8)label[length];
        if(length==11||c<32||c>126||c=='"'||c=='*'||c=='+'||c==','||c=='.'||c=='/'||
           c==':'||c==';'||c=='<'||c=='='||c=='>'||c=='?'||c=='['||c=='\\'||c==']'||c=='|')return STORAGE_INVALID;
        padded[length++]=(char)(c>='a'&&c<='z'?c-32:c);
    }
    if(!length||padded[0]==' '||padded[length-1]==' ')return STORAGE_INVALID;
    struct Fat32Mount* m=&g_mounts[index];
    if(!mount_live(m))return STORAGE_IO;
    int access=mount_write_status(m);if(access)return access;
    u8 primary[512],backup[512],root[512],updated[512];
    if(!flush_fat_cache()||!disk_read_sector(m->disk_id,m->partition_start_lba,primary)||
       !memory_equal(primary,m->boot_identity,sizeof(m->boot_identity)))return STORAGE_IO;
    u32 backup_lba=0;u16 backup_sector=read_u16(primary+50);
    if(backup_sector&&backup_sector!=0xffffU){
        if(backup_sector>=read_u16(primary+14))return STORAGE_IO;
        backup_lba=m->partition_start_lba+backup_sector;
        if(!disk_read_sector(m->disk_id,backup_lba,backup)||backup[510]!=0x55||backup[511]!=0xaa||
           !memory_equal(primary+11,backup+11,56))return STORAGE_IO;
    }
    u32 cluster=m->root_cluster,root_lba=0;u16 root_offset=0;int found=0,ended=0;
    usize free_index=0,logical=0;int have_free=0;
    for(u32 guard=0;cluster>=2U&&cluster<FAT32_EOC;guard++){
        if(guard>=m->data_clusters||cluster>=m->data_clusters+2U)return STORAGE_IO;
        for(u32 sector=0;sector<m->sectors_per_cluster&&!ended;sector++){
            u32 lba=cluster_to_lba(m,cluster)+sector;
            if(!disk_read_sector(m->disk_id,lba,sector_buffer))return STORAGE_IO;
            for(u16 offset=0;offset<512;offset+=32,logical++){
                u8* e=sector_buffer+offset;
                if(!e[0]||e[0]==0xe5){if(!have_free){free_index=logical;have_free=1;}}
                if(!e[0]){ended=1;break;}
                if(e[0]!=0xe5&&e[11]!=FAT_ATTR_LFN&&(e[11]&FAT_ATTR_VOLUME_ID)){
                    if(found||(e[11]&FAT_ATTR_DIRECTORY))return STORAGE_IO;
                    found=1;root_lba=lba;root_offset=offset;
                }
            }
        }
        if(ended)break;
        u32 errors=read_errors;cluster=read_next_cluster(m,cluster);
        if(read_errors!=errors||cluster<2U)return STORAGE_IO;
    }
    if(!found){
        if(!have_free){int rc=find_free_dir_slots(m,m->root_cluster,1,&free_index);if(rc<=0)return rc<0?rc:STORAGE_IO;}
        if(!directory_entry_location(m,m->root_cluster,free_index,&root_lba,&root_offset))return STORAGE_IO;
    }
    if(!disk_read_sector(m->disk_id,root_lba,root))return STORAGE_IO;
    if(!found&&!root[root_offset]){
        u32 next_lba,errors=read_errors;u16 next_offset;
        int next=directory_entry_location(m,m->root_cluster,free_index+1,&next_lba,&next_offset);
        if(read_errors!=errors)return STORAGE_IO;
        if(next&&(!disk_read_sector(m->disk_id,next_lba,sector_buffer)||sector_buffer[next_offset]))
            return STORAGE_IO; /* Do not expose stale entries beyond an end marker. */
    }
    int change_primary=!memory_equal(primary+71,padded,11);
    int change_backup=backup_lba&&!memory_equal(backup+71,padded,11);
    int change_root=!found||!memory_equal(root+root_offset,padded,11);
    int wrote_primary=0,wrote_backup=0;
    if(change_backup){
        memory_copy(updated,backup,512);memory_copy(updated+71,padded,11);
        if(!disk_write_sector(m->disk_id,backup_lba,updated))return STORAGE_IO;
        wrote_backup=1;
    }
    if(change_primary){
        memory_copy(updated,primary,512);memory_copy(updated+71,padded,11);
        if(!disk_write_sector(m->disk_id,m->partition_start_lba,updated))goto failed;
        wrote_primary=1;
    }
    if(change_root){
        memory_copy(updated,root,512);
        if(found)memory_copy(updated+root_offset,padded,11);
        else {
            build_dir_entry(updated+root_offset,padded,FAT_ATTR_VOLUME_ID,0,0);
            updated[root_offset+11]=FAT_ATTR_VOLUME_ID;
        }
        if(!disk_write_sector(m->disk_id,root_lba,updated))goto failed;
    }
    memory_copy(m->boot_identity+71,padded,11);
    memory_copy(m->label,padded,11);m->label[11]=0;
    for(int i=10;i>=0&&m->label[i]==' ';i--)m->label[i]=0;
    return STORAGE_OK;
failed:
    /* FAT32 has no transactional label update. Restore completed writes only
       while the same media is still present; never write to a replacement. */
    if(mount_live(m)){
        if(wrote_primary)(void)disk_write_sector(m->disk_id,m->partition_start_lba,primary);
        if(wrote_backup)(void)disk_write_sector(m->disk_id,backup_lba,backup);
    }
    return STORAGE_IO;
}
#endif
