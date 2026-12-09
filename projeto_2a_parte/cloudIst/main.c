#include "constants.h"
#include "datacenter.h"
#include "lista_clientes.h"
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
#include <signal.h>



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
Recebe mensagem/comando do pipe
Lógica de cada comando mantém-se
*/
int run_command(int fd, DataCenter *dc, double personal_cores, char *result, unsigned int client_id,
    pid_t client_pid, char **list_resp, size_t *list_len, int *ja_reservou){
    char opcode;
    ssize_t ret = read(fd, &opcode, 1);
    if(ret == 0) return -1; //fechou o pipe
    if(ret < 1) return -1; //erro no read
    
    switch (opcode) {
    case DISCONNECT: return -1;
    case DEFINE: {
        VMType vmtype;

        if (parse_define_bin(fd, &vmtype) != 0) {
            fprintf(
                stderr,
                "Invalid define command. See H (help) for usage.\n");
            return -1;
        }
        
        *result = 0;

        if (datacenter_define_VM(dc, &vmtype) != 0) {
            fprintf(stderr, "Failed to define VM.\n");
            *result = 1;
        }

        break;
    }

    case RESERVE: {
        Reservation reservation = {0};

        if (parse_reserve_bin(fd, &reservation) != 0) {
            fprintf(
                stderr,
                "Invalid reserve command. See H (help) for usage.\n");
            return -1;
        }
        reservation.client_id = client_id;
        reservation.client_pid = client_pid;
        if (*ja_reservou){
            fprintf(stderr, "Only one reservation per session \n");
            *result = 1;
            return 0;
        }
        if (datacenter_reserve(dc, &reservation) != 0) {
            fprintf(stderr, "Failed to reserve VMs.\n");
            *result = 1;
            return 0;
        }

        *result = 0;
        *ja_reservou = 1;

        // criar pasta da reserva
        char reserve_dir[MAX_PATH_SIZE];
        if (new_dir_reserve((&reservation)->id, reserve_dir) < 0) {
            *result = 1;
            datacenter_remove_pending(dc, client_id);
            *ja_reservou = 0;
            return 0;
        }

        for (size_t vm_index = 0; vm_index < reservation.num_vms;
                vm_index++) {
            VM *vm = reservation.vms[vm_index];
            char vm_dir[MAX_PATH_SIZE];
            // criar pasta da VM
            if (new_dir_vm(vm->id, reserve_dir, vm_dir) < 0) {
                *result = 1;
                datacenter_remove_pending(dc, client_id);
                *ja_reservou = 0;
                return 0;
            }
            // transferir pasta inputs->pasta vm
            if (transferir_inputs(vm->type->input_folder, vm_dir)) {
                *result = 1;
                datacenter_remove_pending(dc, client_id);
                *ja_reservou = 0;
                return 0;
            };
        }
        break;
    }

    case RUN: {
        
        char id[MAX_STRING_SIZE];

        if (parse_execute_bin(fd, id) != 0) {
            fprintf(
                stderr,
                "Invalid execute command. See H (help) for usage.\n");
            return -1;
        }

        *result = 0;
        if (datacenter_execute(dc, id, personal_cores) != 0) {
            fprintf(stderr, "Failed to execute reservation.\n");
            *result = 1;
        }


        break;
    }

    case LIST:
        //to be changed
        if (datacenter_list_bin(dc, list_resp, list_len) != 0) {
            return -1;
        }

        break;

    default: 
        return -1;
    }
    return 0;
}

void *worker_thread(void *args){
    WorkerArgs *wa = args;
    while(1){
        SessionRequest req;        //request p tirar do buffer
        //usa variável de condição para dormir até aparecer um pedido no buffer
        lista_clientes_pop(wa->queue, &req);           
        //abrir pedido fd
        int pedido_fd = open(req.fifo_pedido, O_RDONLY);
        if (pedido_fd == -1) {
            perror("[ERR]: open failed");
            continue;
        }
        
        //abrir pipe resposta fd
        int resposta_fd = open(req.fifo_resposta, O_WRONLY);
        if (resposta_fd == -1) {
            perror("[ERR]: open failed");
            close(pedido_fd);
            continue;
        }
        
        //mandar resposta do registo pelo fifo de resposta
        if(send_connect_reply(resposta_fd, 0, wa->dc->num_servers, wa->ram, wa->disk, wa->cpu) != 0){
            close(pedido_fd);
            close(resposta_fd);
            continue;
        }

        //ciclo ler->executar(run_command)->responder->ler->...
        char result;
        char *list_resp = NULL;
        size_t list_len = 0;
        int ja_reservou = 0;
        while(run_command(pedido_fd, wa->dc, wa->personal_cores, &result, req.client_id, req.client_pid, 
                &list_resp, &list_len, &ja_reservou) == 0){
            int w;
            if(list_resp != NULL){
                w = write_all(resposta_fd, list_resp, list_len);
                free(list_resp);
                list_resp = NULL;
            }
            else {
                w = write_all(resposta_fd, &result, sizeof(char));
            }
            if(w != 0) break; //desapareceu
        }

        //fim da sessão
        close(pedido_fd);
        close(resposta_fd);
        datacenter_remove_pending(wa->dc, req.client_id);
    }
    return NULL;
}

void *vigilante_thread(void *args){
    DataCenter *dc = (DataCenter *)args;

    while(1){
        datacenter_wait(100);
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);

        //informações a copiar da reserva expirada
        char id[MAX_STRING_SIZE];
        //pids das vms que estão a terminar
        pid_t vm_pids[MAX_RESERVATION_VMS];
        size_t num_pids = 0;
        pid_t client_pid = 0;
        int found = 0;

        pthread_rwlock_wrlock(&dc->rwlock);
        for (size_t i = 0; i < dc->num_reservations; i++) {
            Reservation *res = &dc->reservations[i];
            if (res->state == RES_STATE_RUNNING && !res->terminating &&
                now.tv_sec >= res->deadline) {

                res->terminating = 1;
                strcpy(id, res->id);
                client_pid = res->client_pid;
                for (size_t j = 0; j < res->num_vms; j++)
                    vm_pids[num_pids++] = res->vms[j]->pid;
                found = 1;
                break;                          
            }
        }
        pthread_rwlock_unlock(&dc->rwlock);

        if (!found)
            continue;

        //enviar o SIGTERM
        fprintf(stderr, "[INFO]: reservation %s timed out, sending SIGTERM\n", id);
        for (size_t j = 0; j < num_pids; j++) {
            if (vm_pids[j] > 0)
                kill(vm_pids[j], SIGTERM);
        }

        num_pids = 0;
        for (int t = 0; t < 20; t++) {      // 20 × 100 ms = 2 segundos
            datacenter_wait(100);

            //vai refazendo a lista de vm's enquanto estas vão morrendo
            //hopefully no fim a lista fica vazia
            num_pids = 0;
            pthread_rwlock_rdlock(&dc->rwlock);
            for (size_t i = 0; i < dc->num_reservations; i++) {
                Reservation *res = &dc->reservations[i];

                // procurar a reserva pelo id pois pode ter mudado de posição entre iterações
                if (strcmp(res->id, id) == 0) {         
                    for (size_t j = 0; j < res->num_vms; j++)
                        vm_pids[num_pids++] = res->vms[j]->pid;
                    break;
                }
            }
            pthread_rwlock_unlock(&dc->rwlock);

            if (num_pids == 0)
                break;                             // já foram todas recolhidas
        }

        //se não ficar, mata leão às que sobraram com o sigkill
        if (num_pids > 0)
            fprintf(stderr, "[INFO]: reservation %s: sending SIGKILL to %zu VM(s)\n",
                    id, num_pids);
        for (size_t j = 0; j < num_pids; j++) {
            if (vm_pids[j] > 0)
                kill(vm_pids[j], SIGKILL);
        }

        //avisar o client
        if (client_pid > 0)
            kill(client_pid, SIGUSR1);
    }
}


int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);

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
    
    if(strlen(argv[7]) >= MAX_STRING_SIZE){
        fprintf(stderr, "Invalid command line arguments.\n");
        return 1;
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
        perror("[ERR]: unlink failed");
        exit(EXIT_FAILURE);
    }
    
    /* create pipe */
    if (mkfifo(fifo_reg_name, 0640) != 0) {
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
    
    //criar o buffer lista_clientes
    lista_clientes queue;
    if(lista_clientes_init(&queue, max_clients) != 0){
        fprintf(stderr, "Failed to create queue.\n");
        return 1;
    }
    //preparar os dados das trabalhadoras (struct args)
    WorkerArgs wargs = {
        .queue = &queue,
        .dc = &dc,
        .personal_cores = personal_cores,
        .ram = ram,
        .disk = disk,
        .cpu = cpu,
    };
    //cria-as
    pthread_t workers[max_clients];
    for(size_t i = 0; i < max_clients; i++){
        if(pthread_create(&workers[i], NULL, worker_thread, &wargs) != 0) {
            fprintf(stderr, "Failed to create worker thread.\n");
            return 1;
        }
    }

    pthread_t tid_global;
    pthread_create(&tid_global, NULL, waitGlobal, &dc);
    pthread_t tid_vigilante;
    pthread_create(&tid_vigilante, NULL, vigilante_thread, &dc);

    //lê os pedidos de registo
    int register_pipe_fd = open(fifo_reg_name, O_RDWR);
    if (register_pipe_fd == -1) {
        perror("[ERR]: open failed");
        return 1;
    }

    //parte "anfitriã"
    for(;;){
        //parse das mensagem de registo
        SessionRequest req;
        if(read_connect(register_pipe_fd, req.fifo_pedido, req.fifo_resposta, &req.client_id, &req.client_pid) != 0){
            continue;
        }
        lista_clientes_push(&queue, &req);
    }
}

    /*Encerramento do dc por tratar, supostamente é para lidar com o signal de ctrl c
    Por agora fica unreachable (por isso comentado)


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
    */
