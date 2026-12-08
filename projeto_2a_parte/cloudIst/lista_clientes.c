#include <stdlib.h>
#include "lista_clientes.h"

int lista_clientes_init(lista_clientes *fila, size_t capacity){
    fila->positions = malloc(capacity * sizeof(SessionRequest));
    if(fila->positions == NULL){
        return -1;
    }

    fila->capacity = capacity;
    fila->occupied = 0;
    fila->porta.entra = 0;
    fila->porta.sai = 0;

    pthread_mutex_init(&fila->trinco, NULL);
    pthread_cond_init(&fila->ha_espaco, NULL);
    pthread_cond_init(&fila->ha_pedidos, NULL);
    return 0;
}


static int lista_cheia(lista_clientes *fila){
    return fila->occupied == fila->capacity;
}
static size_t avancar_lista(lista_clientes *fila, size_t lugar){
    lugar = lugar + 1;
    if (lugar == fila->capacity){
        return 0;
    }
    return lugar;    
}


void lista_clientes_push(lista_clientes *fila, const SessionRequest *client){
    pthread_mutex_lock(&fila->trinco);
    while (lista_cheia(fila)){
        pthread_cond_wait(&fila->ha_espaco, &fila->trinco);
    }
    fila->positions[fila->porta.entra] = *client;
    fila->porta.entra = avancar_lista(fila, fila->porta.entra);
    fila->occupied++;

    pthread_mutex_unlock(&fila->trinco);
    pthread_cond_signal(&fila->ha_pedidos);
}

void lista_clientes_pop(lista_clientes *fila, SessionRequest *client){
    pthread_mutex_lock(&fila->trinco);

    while (fila->occupied == 0){
        pthread_cond_wait(&fila->ha_pedidos, &fila->trinco); 
    }

    *client = fila->positions[fila->porta.sai];
    fila->porta.sai = avancar_lista(fila, fila->porta.sai);
    fila->occupied--;

    pthread_mutex_unlock(&fila->trinco);
    pthread_cond_signal(&fila->ha_espaco);
}

void lista_clientes_destroy(lista_clientes *fila){
    pthread_mutex_destroy(&fila->trinco);
    pthread_cond_destroy(&fila->ha_espaco);
    pthread_cond_destroy(&fila->ha_pedidos);
    free(fila->positions);
}