#include <stdlib.h>
#include "lista_clientes.h"

int lista_clientes_init(lista_clientes *fila, size_t capacity){
    fila->positions = malloc(capacity * sizeof(SessionRequest));
    if(fila->positions == NULL){
        return -1;
    }

    fila->capacity = capacity;
    fila->ocupied = 0;
    fila->entra = 0;
    fila->sai = 0;

    pthread_mutex_init(&fila->trinco, NULL);
    pthread_cond_init(&fila->ha_espaco, NULL);
    pthread_cond_init(&fila->ha_pedidos, NULL);
    return 0;
}


int lista_cheia(lista_clientes *fila){
    return fila->ocupied == fila->capacity;
}
static size_t avancar_lista(lista_clientes *fila, size_t lugar){
    lugar = lugar + 1;
    if (lugar == fila->capacity){
        return 0;
    }
    return lugar;    
}


void lista_clientes_push(lista_clientes *fila, const SessionRequest *request){
    pthread_mutex_lock(&fila->trinco);
    while (lista_cheia(fila)){
        pthread_cond_wait(&fila->ha_espaco, &fila->trinco);
    }
    fila->positions[fila->entra] = *request;
    fila->entra = avancar_lista(fila, fila->entra);
    fila->ocupied ++;

    pthread_mutex_unlock(&fila->trinco);
    pthread_cond_signal(&fila->ha_pedidos);
}

void lista_clientes_pop(lista_clientes *fila, SessionRequest *request){

}

void lista_clientes_destroy(lista_clientes *fila){

}