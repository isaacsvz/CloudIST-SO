#include "constants.h"
#include "datacenter.h"
#include "parser.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>




typedef struct {
    DataCenter *dc;
    double personal_cores;
    int fd;
} run_file_args;


void *waitGlobal(void *args){
    
    DataCenter *dc = (DataCenter*) args;
    int status;
    while(1){
        pid_t pid = wait(&status);
        if(pid < 0){
            pthread_rwlock_rdlock(&dc->rwlock);
            int shutdown = dc->shutdown;
            pthread_rwlock_unlock(&dc->rwlock);
            if(shutdown){
                return NULL;
            }
            datacenter_wait(10);
            continue;
        }
        //remove a vm das vms da reserva, se for a última remove a reserva
        //ou seja substitui o reservation_destroy
        VM *vm = NULL;
        pthread_rwlock_wrlock(&dc->rwlock);
        for(size_t i = 0; i < dc->num_reservations && vm == NULL; i++){
            Reservation *res = &dc->reservations[i];
            for(size_t j = 0; j < res->num_vms;j++){
                if(res->vms[j]->pid == pid){
                    vm = res->vms[j];

                    memmove(&res->vms[j], &res->vms[j+1], 
                        (res->num_vms - j - 1) *sizeof(VM *));
                    res->num_vms--;

                    if(res->num_vms == 0) {
                        memmove(&dc->reservations[i], &dc->reservations[i+1],
                        (dc->num_reservations - i - 1) * sizeof(Reservation));
                        dc->num_reservations--;
                    }
                    break;
                }
            }
        }
        if(vm != NULL){
            dc->num_running--;
        }
        pthread_rwlock_unlock(&dc->rwlock);

        if(vm == NULL) continue;

        //devolver recursos
        Server *server = vm->server;
        pthread_rwlock_wrlock(&server->rwlock);
        Resources finished_resources = vm->type->required; 
        resources_add(&server->available, finished_resources);
        vm->state = VM_STATE_TERMINATED;

        //retirar vm de hosted vms do servidor
        for(size_t i = 0; i < server->num_hosted_vms; i++){
            if(server->hosted_vms[i] == vm){
                memmove(&server->hosted_vms[i], &server->hosted_vms[i+1],
                (server->num_hosted_vms - i - 1) * sizeof(VM *));
                server->num_hosted_vms--;
                break;
            }
        }
        pthread_rwlock_unlock(&server->rwlock);
        free(vm);
    }
    return NULL;
    
    
}

//FIX vai passar a ser run command, já não itera comandos num ficheiro
/*
Recebe mensagem/comando
Lógica de cada comando mantém-se
*/
void *run_conf_file(void *args){
    run_file_args * run_file_info = (run_file_args *) args;
    int fd = run_file_info->fd;
    DataCenter *dc = run_file_info->dc;
    double personal_cores = run_file_info->personal_cores;
    
    int runningfile = 1;
    while (runningfile) {
        switch (get_next_command(fd)) {
        case CMD_DEFINE: {
            VMType vmtype;

            if (parse_define(fd, &vmtype) != 0) {
                fprintf(
                    stderr,
                    "Invalid define command. See H (help) for usage.\n");
                continue;
            }

            if (datacenter_define_VM(dc, &vmtype) != 0) {
                fprintf(stderr, "Failed to define VM.\n");
                continue;
            }

            printf("VM successfully defined!\n");

            break;
        }

        case CMD_RESERVE: {
            Reservation reservation = {0};

            size_t num_items =
                parse_reserve(fd, &reservation, MAX_RESERVATIONS_ITEMS);

            if (num_items == 0) {
                fprintf(
                    stderr,
                    "Invalid reserve command. See H (help) for usage.\n");
                continue;
            }

            if (datacenter_reserve(dc, &reservation) != 0) {
                fprintf(stderr, "Failed to reserve VMs.\n");
                continue;
            }

            printf("Reservation made successfully!\n");

            // criar pasta da reserva
            char reserve_dir[MAX_PATH_SIZE];
            if (new_dir_reserve((&reservation)->id, reserve_dir) < 0) {
                continue;
            }

            for (size_t vm_index = 0; vm_index < reservation.num_vms;
                    vm_index++) {
                VM *vm = reservation.vms[vm_index];
                char vm_dir[MAX_PATH_SIZE];
                // criar pasta da VM
                if (new_dir_vm(vm->id, reserve_dir, vm_dir) < 0) {
                    continue;
                }
                // transferir pasta inputs->pasta vm
                if (transferir_inputs(vm->type->input_folder, vm_dir)) {
                    continue;
                };
            }

            break;
        }

        case CMD_EXECUTE:
            char id[MAX_STRING_SIZE];

            if (parse_execute(fd, id) != 0) {
                fprintf(
                    stderr,
                    "Invalid execute command. See H (help) for usage.\n");
                continue;
            }

            if (datacenter_execute(dc, id, personal_cores) != 0) {
                fprintf(stderr, "Failed to execute reservation.\n");
                continue;
            }

            printf("Finished reservation execution!\n");

            break;

        case CMD_LIST:
            if (datacenter_list(dc) != 0) {
                fprintf(stderr, "Failed to list VMs.\n");
                continue;
            }

            break;
        //DELETE maybe
        case CMD_WAIT:
            unsigned int delay;

            if (parse_wait(fd, &delay) != 0) {
                fprintf(stderr,
                        "Invalid wait command. See H (help) for usage.\n");
                continue;
            }

            datacenter_wait(delay);
            break;

        case CMD_INVALID:
            fprintf(stderr, "Invalid Command. See H (help) for usage.\n");
            break;
        
        //DELETE *maybe* daqui p baixo
        case CMD_HELP:
            printf(
                "Spaces between arguments are allowed, but not after "
                "command end.\n"
                "Available commands:\n"
                " D <VM_TYPE_ID> <INPUT_FOLDER> <EXECUTABLE_PATH> "
                "<RAM_NEEDED> <DISK_NEEDED> <VCPU_NEEDED_COUNT>\n"
                " R <RESERVATION_ID> [<VM_TYPE_ID> <COUNT> <SERVER_ID>]+\n"
                " A <RESERVATION_ID>\n"
                " L\n"
                " E <DELAY_MS>\n"
                " H\n");
            break;

        case CMD_EMPTY:
            break;

        case EOC:
            close(fd);
            runningfile = 0;
            break;
        }
    }
    return NULL;
}

int main(int argc, char **argv) {
    DataCenter dc;
    datacenter_init(&dc);

    //FIX atualizar inputs
    if (argc != 8) {
        fprintf(stderr,
                "Usage: %s <servers> <ram> <disk> <cpus> "
                "<personal_cpu_cores> <max_clients> <nome_do_FIFO_de_registo>\n",
                argv[0]);
        return 1;
    }

    size_t servers;
    size_t ram;
    size_t disk;
    double cpu;
    double personal_cores;
    size_t max_clients;
    char fifo_reg_name[MAX_STRING_SIZE];
    
    //FIX atualizar o tratamento
    if (parse_size_t_arg(argv[1], &servers) != 0 ||
    parse_size_t_arg(argv[2], &ram) != 0 ||
    parse_size_t_arg(argv[3], &disk) != 0 ||
    parse_double_arg(argv[4], &cpu) != 0 ||
    parse_double_arg(argv[5], &personal_cores) != 0 ||
    parse_size_t_arg(argv[6], &max_clients) != 0) {
        fprintf(stderr, "Invalid command line arguments.\n");
        return 1;
    }
    
    if(strlen(argv[7]) > MAX_STRING_SIZE){
        fprintf(stderr, "Invalid command line arguments.\n");
    }
    strcpy(fifo_reg_name, argv[7]);

    Resources resources = {.ram = ram,
                           .disk = disk,
                           .cpu = cpu,
                           .personal_cpu_cores = personal_cores};

    if (datacenter_configure(&dc, servers, &resources) != 0) {
        fprintf(stderr, "Failed to configure Data Center.\n");
        return 1;
    }

    //criar e abrir pipe de registo
    /* remove pipe if it exists */
    if (unlink(fifo_reg_name) != 0 && errno != ENOENT) {
        perror("[ERR]: unlink(%s) failed");
        exit(EXIT_FAILURE);
    }
    
    /* create pipe */
    if (mkfifo(fifo_reg_name, MAX_STRING_SIZE) != 0) {
        perror("[ERR]: mkfifo failed");
        exit(EXIT_FAILURE);
    }

    //Garantir que /tmp/Cloudist existe, caso contrário cria-a
    if(mkdir("/tmp/CloudIST-117753", 0777) == -1 && errno != EEXIST){
        perror("Failed to create /tmp/CloudIST-117753");
        return 1;
    }
    
    if(max_clients == 0){
        fprintf(stderr, "max_clients must be at least 1.\n");
        return 1;
    }
    
    //FIX server já não corre ficheiros
    /*
    (1.1)
     *Não são criadas mais threads
    (ciclo)
    A thread atual lê do pipe os pedidos de connect e "inicia sessão" (id's e tal)
    Abre (?) os pipes de pedido e resposta
    (ciclo)
    vai lendo os pedidos e dá-os ao "run_conf_file" que vai passar a run_command
    até um dos pedidos ser disconnect 
    (fim ciclo)
    (fim ciclo)
    */
    pthread_t tid_global;
    pthread_create(&tid_global, NULL, waitGlobal, &dc);
    //lê os inicios de sessão
    for(;;){
        
        /**
         * open pipe for reading
         * this waits for someone (clients) to open it for writing
         */
        int register_pipe_fd = open(fifo_reg_name, O_RDONLY);
        if (register_pipe_fd == -1) {
            perror("[ERR]: open failed");
            exit(EXIT_FAILURE);
        }

        //ler registo
        char buffer[MAX_STRING_SIZE];
        ssize_t ret_read = read(register_pipe_fd, buffer, MAX_STRING_SIZE - 1);
        if (ret_read == 0) {
            // ret == 0 indicates EOF
            continue;
        } else if (ret_read == -1) {
            // ret == -1 indicates error
            fprintf(stderr, "[ERR]: read failed: %s\n", strerror(errno));
            exit(EXIT_FAILURE);
        }
        //parse da mensagem recebida
        char fifo_pedido[MAX_STRING_SIZE];
        char fifo_resposta[MAX_STRING_SIZE];
        int client_id = parse_register_message(buffer, fifo_pedido, fifo_resposta);
        client_id++; //SO PARA COMPILAR - APAGAR ASSIM QUE FOR PRECISO USAR
        //abrir pipe resposta fd
        int resposta_fd = open(fifo_resposta, O_WRONLY);
        if (resposta_fd == -1) {
            perror("[ERR]: open failed");
            exit(EXIT_FAILURE);
        }

        //mandar resposta do registo pelo fifo de resposta
        char reply[MAX_STRING_SIZE];
        snprintf(reply, MAX_STRING_SIZE, "0 %d %d %d %.2f", (int)dc.num_servers, (int)ram, (int)disk, cpu);
        size_t len = strlen(reply);
        size_t written = 0;
        while (written < len) {
            ssize_t ret_write = write(resposta_fd, reply + written, len - written);
            if (ret_write < 0) {
                perror("[ERR]: write failed");
                exit(EXIT_FAILURE);
            }
            written += (size_t)ret_write;
        }

        //abrir pedido fd
        int pedido_fd = open(fifo_pedido, O_RDONLY);
        if (pedido_fd == -1) {
            perror("[ERR]: open failed");
            exit(EXIT_FAILURE);
        }

        ssize_t ret_read_pedido;
        while(ret_read_pedido != 0){
            char buffer_pedido[MAX_STRING_SIZE];
            ret_read_pedido = read(register_pipe_fd, buffer_pedido, MAX_STRING_SIZE - 1);
            if (ret_read_pedido == 0) {
                // ret == 0 indicates EOF
                break;
            } else if (ret_read_pedido == -1) {
                // ret == -1 indicates error
                fprintf(stderr, "[ERR]: read failed: %s\n", strerror(errno));
                exit(EXIT_FAILURE);
            }

            //runcommand com a messagem
            //enviar resposta 
        }
        //ciclo ler->executar(run_command)->responder->ler->...
    }





    //Esperar que todas terminem, como o execute já não espera, só o waitGlobal
    while(1){
        pthread_rwlock_rdlock(&dc.rwlock);
        size_t running = dc.num_running;
        pthread_rwlock_unlock(&dc.rwlock);
        if(running == 0) break;
        datacenter_wait(10);
    }

    //DELETE supostamente o código nem chega cá porque é suposto estar sempre a correr, mas não sei né
    pthread_rwlock_wrlock(&dc.rwlock);
    dc.shutdown = 1;
    pthread_rwlock_unlock(&dc.rwlock);
    //Esperar a thread do global
    pthread_join(tid_global, NULL);
    datacenter_destroy(&dc);
    return 0;
}