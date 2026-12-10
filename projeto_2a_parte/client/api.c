#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>

#include "api.h"
#include "parser.h"

static int request = -1; // Canal de pedidos
static int response = -1; // Canal de respostas
static char client_req_path[MAX_PIPE_PATH_LENGTH]; // Caminho do FIFO de pedido
static char client_resp_path[MAX_PIPE_PATH_LENGTH]; // Caminho do FIFO de resposta

volatile sig_atomic_t reserva_expirou = 0;

static int write_all(int fd, void const *buf, size_t len){
    size_t written = 0; // contador para bytes já escritos
    char const *data = (char const *)buf; 

    while (written < len){
        char const *next = data + written;
        size_t bytes_left = len - written;

        ssize_t sent = write(fd, next, bytes_left);
        if (sent < 0){
            if (errno == EINTR) continue;
            perror("[ERR]: write failed");
            return -1;
        }
        written += (size_t)sent;
    }
    return 1;
}

static int read_all(int fd, void *buf, size_t len){
    size_t tot_read = 0; // contador para bytes já lidos 
    char *data = (char *)buf;

    while(tot_read < len){
        char *next = data + tot_read;
        size_t bytes_left = len - tot_read;

        ssize_t read_now = read(fd, next, bytes_left);
        if (read_now == 0){
            return 0;
        }
        if (read_now < 0){
            if (errno == EINTR) continue;
            perror("[ERR]: read failed");
            return -1;
        }
        tot_read += (size_t)read_now;
    }
    return 1;
}

void pretty_print_cloud_specs(size_t num_servers, size_t ram, size_t disk, double cpus) {
    printf("╔══════════════════════════════════════════╗\n");
    printf("║         CloudIST - Connected!            ║\n");
    printf("╠══════════════════════════════════════════╣\n");
    printf("║                                          ║\n");
    printf("║  Servers       : %-24zu║\n", num_servers);
    printf("║  RAM / Server  : %-24zu║\n", ram);
    printf("║  Disk / Server : %-24zu║\n", disk);
    printf("║  CPUs / Server : %-24.2f║\n", cpus);
    printf("║                                          ║\n");
    printf("╚══════════════════════════════════════════╝\n");
    printf("\n");
}

char *convert_vm_state_to_string(VMState state) {
    switch (state) {
        case VM_STATE_RESERVED:   return "RESERVED";
        case VM_STATE_RUNNING:    return "RUNNING";
        case VM_STATE_TERMINATED: return "TERMINATED";
        default:                  return "UNKNOWN";
    }
}

void print_vm(char * vm_id, char * vm_type_id, size_t server_id, char vm_state) {
    printf("VM ID : %s | VM Type: %s | Server ID: %zu | State: %s\n",
                vm_id,
                vm_type_id,
                server_id,
                convert_vm_state_to_string((VMState) vm_state));
}

/* Liga o cliente ao servidor*/
int cloudIst_connect(char const* req_pipe_path, char const* resp_pipe_path, char const* server_pipe_path, unsigned int client_id) {

    if (strlen(req_pipe_path) >= MAX_PIPE_PATH_LENGTH || strlen(resp_pipe_path) >= MAX_PIPE_PATH_LENGTH){
        fprintf(stderr, "[ERR]: pipe name too long\n");
        return 1;
    }

    // Guarda os caminhos pra usar no envio e apagar no disconnect
    strcpy(client_req_path, req_pipe_path);
    strcpy(client_resp_path, resp_pipe_path);

    // Apaga os FIFOS antigos com o mesmo nome e cria o FIFO de pedido e de resposta
    if (unlink(req_pipe_path) != 0 && errno != ENOENT) {
        perror("[ERR]: unlink failed");
        return 1;
    }

    if (mkfifo(req_pipe_path, 0640) != 0) {
        perror("[ERR]: mkfifo failed");
        return 1;
    }

    if (unlink(resp_pipe_path) != 0 && errno != ENOENT) {
        perror("[ERR]: unlink failed");
        unlink(req_pipe_path);
        return 1;
    }

    if (mkfifo(resp_pipe_path, 0640) != 0){
        perror("[ERR]: mkfifo failed");
        unlink(req_pipe_path);  
        return 1;
    }

    // Abre o pipe do servidor
    int reg_req = open(server_pipe_path, O_WRONLY);
    if (reg_req == -1) {
        perror("[ERR]: open failed");
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }

    // Monta a msg de connect num só buffer
    char opcode = (char)CONNECT; // Apanha o opcode
    pid_t pid = getpid();
    char msg[sizeof(opcode) + 2 * MAX_PIPE_PATH_LENGTH + sizeof(client_id) + sizeof(pid)];
    size_t off = 0; // Lugar onde se escreve o próximo argumento 

    memcpy(msg + off, &opcode, sizeof(opcode));
    off += sizeof(opcode);
    memcpy(msg + off, client_req_path, MAX_PIPE_PATH_LENGTH);
    off += MAX_PIPE_PATH_LENGTH;
    memcpy(msg + off, client_resp_path, MAX_PIPE_PATH_LENGTH);
    off += MAX_PIPE_PATH_LENGTH;
    memcpy(msg + off, &client_id, sizeof(client_id));
    off += sizeof(client_id);
    memcpy(msg + off, &pid, sizeof(pid));
    off += sizeof(pid);

    if (write_all(reg_req, msg, off) != 1){
        close(reg_req);
        unlink(req_pipe_path);
        unlink(resp_pipe_path);
        return 1;
    }
    close(reg_req);

    // Abre o canal de pedidos e o de respostas
    request = open(client_req_path, O_WRONLY);
    if (request == -1) {
            perror("[ERR]: open request failed");
            unlink(client_req_path);
            unlink(client_resp_path);
            return 1;
    }
    response = open(client_resp_path, O_RDONLY);
    if (response == -1) {
            perror("[ERR]: open response failed");
            close(request);
            request = -1;
            unlink(client_req_path);
            unlink(client_resp_path);
            return 1;
    }

    // Resposta do servidor
    char result = 1;
    size_t num_servers = 0, ram = 0, disk = 0;
    double cpus = 0.0;

    if (read_all(response, &result, sizeof(result)) != 1 ||
        read_all(response, &num_servers, sizeof(num_servers)) != 1 ||
        read_all(response, &ram, sizeof(ram)) != 1 ||
        read_all(response, &disk, sizeof(disk)) != 1 ||
        read_all(response, &cpus, sizeof(cpus)) != 1) {
        close(request);
        close(response);
        request = -1;
        response = -1;
        unlink(client_req_path);
        unlink(client_resp_path);
        return 1;
    }

    // Se o servidor recusou a ligação limpa tudp
    if (result != 0){
        close(request);
        close(response);
        request = -1;
        response = -1;
        unlink(client_req_path);
        unlink(resp_pipe_path);
        return 1;
    }

    //Print server's specifications to stdout
    pretty_print_cloud_specs(num_servers, ram, disk, cpus);
    return 0;
}

/* Termina a ligação com o servidor */
int cloudIst_disconnect(void){
    char opcode = (char)DISCONNECT; // Apanha o opcode
    int final_ret = 0;
    if (write_all(request, &opcode, sizeof(opcode)) != 1){
        final_ret = 1;
    }

    // Fecha os canais e marca-os como desligados
    close(request);
    close(response);
    request = -1;
    response = -1;

    // Remove os FIFOS do sistema
    if (unlink(client_req_path) != 0 && errno != ENOENT) {
        perror("[ERR]: unlink failed");
        final_ret = 1;
    }
    if (unlink(client_resp_path) != 0 && errno != ENOENT) {
        perror("[ERR]: unlink failed");
        final_ret = 1;
    }

    return final_ret;
}

/* Define um tipo de VM */
int cloudIst_define(VMType vm_type) {
    char opcode = (char)DEFINE; 
    size_t ram = vm_type.required.ram;
    size_t disk = vm_type.required.disk;
    double cpu = vm_type.required.cpu;


    if (write_all(request, &opcode, sizeof(opcode)) != 1 ||
        write_all(request, vm_type.id, MAX_STRING_SIZE) != 1 ||
        write_all(request, vm_type.input_folder, MAX_PATH_SIZE) != 1 ||
        write_all(request, vm_type.exec_path, MAX_PATH_SIZE) != 1 || 
        write_all(request, &ram, sizeof(ram)) != 1 ||
        write_all(request, &disk, sizeof(disk)) != 1 ||
        write_all(request, &cpu, sizeof(cpu)) != 1){
        return 1;
    }
    
    char result = 1;
    if (read_all(response, &result, sizeof(result)) != 1){
        return 1;
    }
    if(result != 0){
        return 1;
    }
    return 0;
}

/* Cria uma reserva no servior */
int cloudIst_reserve(Reservation reservation){
    char opcode = (char)RESERVE;
    size_t count = reservation.items_count;
    size_t i;
    unsigned int timeout = reservation.timeout;

    if (write_all(request, &opcode, sizeof(opcode)) != 1 ||
        write_all(request, reservation.id, MAX_STRING_SIZE) != 1 ||
        write_all(request, &timeout, sizeof(timeout)) != 1 ||
        write_all(request, &count, sizeof(count)) != 1){
        return 1;
    }
    // Envia cada informação de cada reserva
    for (i = 0; i < count; i++){
        char *vm_type_id = reservation.items[i].vm_type_id;
        size_t amount = reservation.items[i].amount;
        size_t server_id = reservation.items[i].server_id;
        
        if (write_all(request, vm_type_id, MAX_STRING_SIZE) != 1 ||
            write_all(request, &amount, sizeof(amount)) != 1 ||
            write_all(request, &server_id, sizeof(server_id)) != 1){
            return 1;
        }
    }
    char result = 1;
    if(read_all(response, &result, sizeof(result)) != 1){
        return 1; 
    }
    if(result != 0){
        return 1;
    }
    return 0;
}

/* Lança as VMS da reserva */
int cloudIst_run(char *reservation_id) {
    char opcode = (char)EXE;
    if (write_all(request, &opcode, sizeof(opcode)) != 1 ||
        write_all(request, reservation_id, MAX_STRING_SIZE) != 1){
            return 1;
    }

    char result = 1;
    if (read_all(response, &result, sizeof(result)) != 1){
        return 1;
    }
    if(result != 0){
        return 1;
    }
    return 0;
}

/* Lista as VMS */
int cloudIst_list_vms() {
    char opcode = (char)LIST;
    if (write_all(request, &opcode, sizeof(opcode)) != 1){
        return 1;
    }

    char result = 1;
    size_t num_vms;
    size_t i;
    if (read_all(response, &result, sizeof(result)) != 1 ||
        read_all(response, &num_vms, sizeof(num_vms)) != 1){
        return 1;
    }
    // Lê os campos de cada VM uma de cada vez
    for (i = 0; i < num_vms; i++){
        char vm_id[MAX_VM_ID_STRING];
        char vm_type_id[MAX_STRING_SIZE];
        int client_id;
        size_t server_id;
        char vm_state;

        if (read_all(response, vm_id, MAX_VM_ID_STRING) != 1 ||
            read_all(response, vm_type_id, MAX_STRING_SIZE) != 1 ||
            read_all(response, &client_id, sizeof(client_id)) != 1 ||
            read_all(response, &server_id, sizeof(server_id)) != 1 ||
            read_all(response, &vm_state, sizeof(vm_state)) != 1){
            return 1;
        }

        print_vm(vm_id, vm_type_id, server_id, vm_state);
    }   
    if (result != 0){
        return 1;
    }
    return 0;
}


int send_command(ParsedCommand *cmd) {

    switch (cmd->type) {
        case CMD_DEFINE:
            if (cloudIst_define(cmd->data.vmtype)) {
                fprintf(stderr, "Error defining VM type %s\n", cmd->data.vmtype.id);
            } else {
                fprintf(stdout, "Defined VM %s\n", cmd->data.vmtype.id);
            }
            break;

        case CMD_RESERVE:
            if (cloudIst_reserve(cmd->data.reservation)) {
                fprintf(stderr, "Error making reservation %s\n", cmd->data.reservation.id);
            } else {
                fprintf(stdout, "Reserved %s\n", cmd->data.reservation.id);
            }
            break;

        case CMD_EXECUTE:
            if (cloudIst_run(cmd->data.id)) {
                fprintf(stderr, "Failed to execute reservation %s.\n", cmd->data.id);
            } else {
                printf("Running reservation %s\n", cmd->data.id);
            }
            break;

        case CMD_LIST:
            if (cloudIst_list_vms()) {
                fprintf(stderr, "Failed to list VMs.\n");
            } else {
                printf("show list\n");
            }
            break;

        case CMD_WAIT:
            if (cmd->data.delay > 0) {
                printf("Waiting...\n");
                struct timespec delay = {
                    .tv_sec = (time_t)(cmd->data.delay / 1000U),
                    .tv_nsec = (long)(cmd->data.delay % 1000U) * 1000000L
                };
                nanosleep(&delay, NULL);
            }
            break;
            
        case CMD_EMPTY:
            break;

        case CMD_HELP: 
            break;

        case CMD_INVALID:
            return 1;

        case EOC:
            return 1;

    }

    return 0;
}