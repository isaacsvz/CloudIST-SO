#ifndef PCQ_H
#define PCQ_H

#include <pthread.h>
#include <stddef.h>
#include <sys/types.h>
#include "constants.h" 

typedef struct {
    char fifo_pedido[MAX_STRING_SIZE];
    char fifo_resposta[MAX_STRING_SIZE];
    unsigned int client_id;
} SessionRequest;


typedef struct {
    char request_fifo[MAX_STRING_SIZE];
    char response_fifo[MAX_STRING_SIZE];
    unsigned int client_id;
} Connect;

typedef struct{
    SessionRequest *positions;   
    size_t capacity;         
    size_t ocupied;           
    size_t next; 
    
    pthread_mutex_t trinco;
    pthread_cond_t  ha_espaco;
    pthread_cond_t ha_pedidos;
}pcq_t;

int pcq_init(pcq_t *fila, size_t capacity);

void pcq_push(pcq_t *fila, const SessionRequest *request);

void pcq_pop(pcq_t *fila, Connect *request);

void pcq_destroy(pcq_t *fila);

#endif