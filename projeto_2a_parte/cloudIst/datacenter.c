#include "datacenter.h"
#include "datacenter_utils.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>

#define LIST_ENTRY_SIZE (44 + MAX_STRING_SIZE + sizeof(int) + sizeof(size_t) + sizeof(char))
#define LIST_HEADER_SIZE (sizeof(char) + sizeof(size_t))


void datacenter_init(DataCenter *dc) {
    dc->servers = NULL;
    dc->num_servers = 0;

    dc->num_vm_types = 0;

    dc->num_reservations = 0;

    dc->configured = 0;

    dc->num_running = 0;
    dc->shutdown = 0;
}

void datacenter_destroy(DataCenter *dc) {
    for (size_t i = 0; i < dc->num_servers; i++) {
        for (size_t j = 0; j < dc->servers[i].num_hosted_vms; j++) {
            free(dc->servers[i].hosted_vms[j]);
        }
    }
    free(dc->servers);
}

int datacenter_configure(DataCenter *dc, size_t num_servers,
                         Resources *resources) {
    if (dc->configured) {
        fprintf(stderr, "Data Center is already configured!\n");
        return 1;
    }

    if (num_servers == 0 || resources->ram == 0 || resources->disk == 0 ||
        resources->cpu <= 0.0) {
        fprintf(stderr, "Invalid configuration values.\n");
        return 1;
    }

    dc->servers = (Server *)malloc(num_servers * sizeof(Server));

    if (dc->servers == NULL) {
        fprintf(stderr, "Failed to allocate memory for servers.\n");
        return 1;
    }

    for (size_t i = 0; i < num_servers; i++) {
        dc->servers[i].id = i + 1;
        dc->servers[i].total = *resources;
        dc->servers[i].available = *resources;
        dc->servers[i].num_hosted_vms = 0;
        //init lock
        pthread_rwlock_init(&dc->servers[i].rwlock, NULL);

    }

    dc->num_servers = num_servers;
    dc->configured = 1;
    pthread_rwlock_init(&dc->rwlock, NULL);

    return 0;
}

int datacenter_define_VM(DataCenter *dc, VMType *type) {
    if (!dc->configured) {
        fprintf(stderr, "Data Center needs to be configured!\n");
        return 1;
    }

    if (!file_exists(type->exec_path)) {
        fprintf(stderr, "Invalid executable path.\n");
        return 1;
    }

    if (!path_exists(type->input_folder)) {
        fprintf(stderr, "Invalid input folder.\n");
        return 1;
    }

    // fechar dc wide trinco
    pthread_rwlock_wrlock(&dc->rwlock);
    if (VMType_exists(dc, type->id) != NULL) {
        fprintf(stderr, "VM type with id %s already exists.\n", type->id);
        // abrir
        pthread_rwlock_unlock(&dc->rwlock);
        return 1;
    }
    
    if (dc->num_vm_types >= MAX_VM_TYPES) {
        fprintf(stderr, "Maximum of VM types reached.\n");
        // abrir
        pthread_rwlock_unlock(&dc->rwlock);
        return 1;
    }
    
    dc->vm_types[dc->num_vm_types++] = *type;
    pthread_rwlock_unlock(&dc->rwlock);
    // abrir
    return 0;
}

int datacenter_reserve(DataCenter *dc, Reservation *reservation) {
    if (!dc->configured) {
        fprintf(stderr, "Data Center needs to be configured!\n");
        return 1;
    }
    // lista de pointers servidores envolvidos
    Server * envolved_servers[MAX_RESERVATIONS_ITEMS]; // worst case scenario todas as vms trabalham num server diferente
    size_t num_envolved_servers = 0;
    for (size_t i = 0; i < reservation->items_count; i++) {
        size_t server_id = reservation->items[i].server_id;
        if(server_id == 0 || server_id > dc->num_servers){
            printf("Invalid server in reservation\n");
            return 1;
        }
        envolved_servers[num_envolved_servers++] = &dc->servers[server_id- 1];
    }

    //ordenar e tirar repetidos
    num_envolved_servers = sort_and_dedup_server_ptrs(envolved_servers, num_envolved_servers);
    
    // lock todos os servidores involvidos
    for(size_t i = 0; i < num_envolved_servers; i++){
        pthread_rwlock_wrlock(&envolved_servers[i]->rwlock);
    }
    
    if (reservation_validate(dc, reservation) != 0) {
        //unlock servers
        for(int i = 0; i < (int)num_envolved_servers; i++){
            pthread_rwlock_unlock(&envolved_servers[i]->rwlock);
        }
        return 1;
    }

    pthread_rwlock_wrlock(&dc->rwlock);
    if (dc->num_reservations >= MAX_RESERVATIONS) {
        fprintf(stderr, "Max number of reservations reached\n");
        // unlock dc
        pthread_rwlock_unlock(&dc->rwlock);
        //unlock servers
        for(int i = 0; i < (int)num_envolved_servers; i++){
            pthread_rwlock_unlock(&envolved_servers[i]->rwlock);
        }
        return 1;
    }
    
    if (reservation_commit(dc, reservation) != 0){
        // unlock dc
        pthread_rwlock_unlock(&dc->rwlock);
        //unlock servers
        for(int i = 0; i < (int)num_envolved_servers; i++){
            pthread_rwlock_unlock(&envolved_servers[i]->rwlock);
        }
        return 1;
    }
        
    dc->reservations[dc->num_reservations] = *reservation;
    dc->num_reservations++;
    // unlock dc
    pthread_rwlock_unlock(&dc->rwlock);
    // unlock servers
    for(int i = 0; i < (int)num_envolved_servers; i++){
        pthread_rwlock_unlock(&envolved_servers[i]->rwlock);
    }

    return 0;
}

int datacenter_execute(DataCenter *dc, const char *reservation_id,
                       double personal_cores) {
    if (!dc->configured) {
        fprintf(stderr, "Data Center needs to be configured!\n");
        return 1;
    }

    /**
     * datacenteer_execute apenas starts up as VM'S
     * não espera acabarem / devolve recursos
     * não as destrói
     * não põe o state a finished 
     * waitGlobal trata disso
     */


    VM *vms[MAX_RESERVATION_VMS];
    size_t num_vms = 0; 
    //procura, verifica "pending", "marca running"
    if(find_pending_reservation(dc, reservation_id, vms, &num_vms) != 0){
        return 1;
    }

    if (spawn_all_vms(vms, num_vms, reservation_id, dc, personal_cores) != 0){
        return 1;
    }

    return 0;
}

int datacenter_list(DataCenter *dc) {
    if (!dc->configured) {
        fprintf(stderr, "Data Center needs to be configured!\n");
        return 1;
    }

    printf("=================================== DATA CENTER STATUS "
           "===================================\n");
    printf("\n[ PHYSICAL SERVERS ] (%zu total)\n", dc->num_servers);
    printf("-------------------------------------------------------------------"
           "-----------------------\n");

    for (size_t i = 0; i < dc->num_servers; i++) {
        
        Server *server = &dc->servers[i];
        //lock para leitura
        pthread_rwlock_rdlock(&server->rwlock);
        Resources used = server->total;
        resources_sub(&used, server->available);

        printf(" Server #%zu\n", server->id);
        printf("   ├─ Resources Total     : %6.2f vCPUs | %3zu GB RAM | %3zu "
               "GB Disk\n",
               server->total.cpu, server->total.ram, server->total.disk);
        printf("   ├─ Resources Used      : %6.2f vCPUs | %3zu GB RAM | %3zu "
               "GB Disk\n",
               used.cpu, used.ram, used.disk);
        printf("   ├─ Resources Available : %6.2f vCPUs | %3zu GB RAM | %3zu "
               "GB Disk\n",
               server->available.cpu, server->available.ram,
               server->available.disk);
        printf("   └─ Hosted VMs (%zu):\n", server->num_hosted_vms);

        if (server->num_hosted_vms == 0) {
            printf("        (None)\n");
        } else {
            for (size_t j = 0; j < server->num_hosted_vms; j++) {
                VM *vm = server->hosted_vms[j];
                const char *prefix =
                    (j == server->num_hosted_vms - 1) ? "└──" : "├──";

                printf("        %s VM ID : %-16s | Type: %-10s | State: %-10s",
                       prefix, vm->id, vm->type ? vm->type->id : "Unknown",
                       vm_state_to_string(vm->state));

                if (vm->state == VM_STATE_RUNNING) {
                    printf(" | PID: %d", (int)vm->pid);
                }
                printf("\n");
            }
        }
        pthread_rwlock_unlock(&server->rwlock);
        printf("\n");
    }
    // lock de leitura do dc
    pthread_rwlock_rdlock(&dc->rwlock);
    printf("[ DEFINED VM TYPES ] (%zu registered)\n", dc->num_vm_types);
    printf("-------------------------------------------------------------------"
           "-----------------------\n");
    if (dc->num_vm_types == 0) {
        printf(" (None)\n\n");
    } else {
        for (size_t i = 0; i < dc->num_vm_types; i++) {
            VMType vt = dc->vm_types[i];
            printf("  * Type ID: %-12s | Requirements: %.2f vCPU, %zu GB RAM, "
                   "%zu GB Disk\n",
                   vt.id, vt.required.cpu, vt.required.ram, vt.required.disk);
            printf("    ├─ Executable : %s\n", vt.exec_path);
            printf("    └─ Input Dir  : %s\n\n", vt.input_folder);
        }
        printf("\n");
    }
    printf("[ RESERVATIONS ] (%zu total)\n", dc->num_reservations);
    printf("-------------------------------------------------------------------"
           "-----------------------\n");
    if (dc->num_reservations == 0) {
        printf(" (None)\n\n");
    } else {
        for (size_t i = 0; i < dc->num_reservations; i++) {
            Reservation res = dc->reservations[i];
            printf("  * Reservation ID: %-12s | State: %-8s | Total VMs: %zu\n",
                   res.id, res_state_to_string(res.state), res.num_vms);

            printf("    ├─ Requested Pairs:\n");
            for (size_t k = 0; k < res.items_count; k++) {
                printf("    │    • %-12s : %zu unit(s)\n",
                       res.items[k].vm_type_id, res.items[k].amount);
            }

            printf("    └─ Allocated VMs:\n");
            if (res.num_vms == 0) {
                printf("         (None)\n");
            } else {
                for (size_t k = 0; k < res.num_vms; k++) {
                    VM *vm = res.vms[k];
                    const char *prefix = (k == res.num_vms - 1) ? "└──" : "├──";
                    printf("         %s ID: %-15s | Host Server: #%zu\n",
                           prefix, vm->id, vm->server->id);
                }
            }
            printf("\n");
        }
    }
    pthread_rwlock_unlock(&dc->rwlock);
    printf("================================================================---"
           "-----------------------\n\n");
    return 0;
}


int datacenter_list_bin(DataCenter *dc, char **out, size_t *out_len) {
    // o máximo possível de VMs: todos os servidores cheios
    size_t max_vms = dc->num_servers * MAX_HOSTED_VMS;
    char *buf = malloc(LIST_HEADER_SIZE + max_vms * LIST_ENTRY_SIZE);
    if (buf == NULL) return 1;

    size_t off = LIST_HEADER_SIZE;   // o cabeçalho é preenchido no fim
    size_t num_vms = 0;

    for (size_t i = 0; i < dc->num_servers; i++) {
        Server *server = &dc->servers[i];

        pthread_rwlock_rdlock(&server->rwlock);
        for (size_t j = 0; j < server->num_hosted_vms; j++) {
            VM *vm = server->hosted_vms[j];
            int client_id = (int)vm->client_id;
            char state = (char)vm->state;

            memcpy(buf + off, vm->id, 44);                   
            off += 44;
            memcpy(buf + off, vm->type->id, MAX_STRING_SIZE); 
            off += MAX_STRING_SIZE;
            memcpy(buf + off, &client_id, sizeof(int));      
            off += sizeof(int);
            memcpy(buf + off, &server->id, sizeof(size_t));  
            off += sizeof(size_t);
            memcpy(buf + off, &state, sizeof(char));         
            off += sizeof(char);
            
            num_vms++;
        }
        pthread_rwlock_unlock(&server->rwlock);
    }

    // cabeçalho: result = 0 e o número de VMs
    char result = 0;
    memcpy(buf, &result, sizeof(char));
    memcpy(buf + sizeof(char), &num_vms, sizeof(size_t));

    *out = buf;
    *out_len = off;
    return 0;
}

void datacenter_wait(unsigned int delay_ms) {
    struct timespec delay =
        (struct timespec){delay_ms / 1000, (delay_ms % 1000) * 1000000};
    nanosleep(&delay, NULL);
}

void datacenter_remove_pending(DataCenter *dc, unsigned int client_id) {
    VM *vms[MAX_RESERVATION_VMS];
    size_t num_vms = 0;

    //lock do dc: encontrar a reserva PENDING deste cliente,
    //guardar as VMs e tirá-la da lista
    pthread_rwlock_wrlock(&dc->rwlock);
    for (size_t i = 0; i < dc->num_reservations; i++) {
        Reservation *res = &dc->reservations[i];
        if (res->client_id == client_id && res->state == RES_STATE_PENDING) {
            num_vms = res->num_vms;
            for (size_t k = 0; k < num_vms; k++)
                vms[k] = res->vms[k];

            memmove(&dc->reservations[i], &dc->reservations[i + 1],
                    (dc->num_reservations - i - 1) * sizeof(Reservation));
            dc->num_reservations--;
            break;      // só há uma reserva por sessão
        }
    }
    pthread_rwlock_unlock(&dc->rwlock);

    //Com o lock de cada servidor: devolver recursos, tirar de hosted_vms, libertar
    for (size_t k = 0; k < num_vms; k++) {
        VM *vm = vms[k];
        Server *server = vm->server;

        pthread_rwlock_wrlock(&server->rwlock);
        resources_add(&server->available, vm->type->required);
        for (size_t j = 0; j < server->num_hosted_vms; j++) {
            if (server->hosted_vms[j] == vm) {
                memmove(&server->hosted_vms[j], &server->hosted_vms[j + 1],
                        (server->num_hosted_vms - j - 1) * sizeof(VM *));
                server->num_hosted_vms--;
                break;
            }
        }
        pthread_rwlock_unlock(&server->rwlock);

        free(vm);
    }
}