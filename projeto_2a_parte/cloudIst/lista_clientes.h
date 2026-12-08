#ifndef LISTA_CLIENTES_H
#define LISTA_CLIENTES_H

#include <pthread.h>
#include <stddef.h>
#include <sys/types.h>
#include "constants.h" 

typedef struct {
    char fifo_pedido[MAX_STRING_SIZE];
    char fifo_resposta[MAX_STRING_SIZE];
    unsigned int client_id;
    pid_t client_pid;
} SessionRequest;

typedef struct{
    size_t entra;
    size_t sai;
} Lista;

typedef struct{
    SessionRequest *positions;   
    size_t capacity;         
    size_t occupied;           
    
    Lista lista;
    
    pthread_mutex_t trinco;
    pthread_cond_t  ha_espaco;
    pthread_cond_t ha_pedidos;
}lista_clientes;

int lista_clientes_init(lista_clientes *fila, size_t capacity);

void lista_clientes_push(lista_clientes *fila, const SessionRequest *cliente);

void lista_clientes_pop(lista_clientes *fila, SessionRequest *cliente);

void lista_clientes_destroy(lista_clientes *fila);

#endif