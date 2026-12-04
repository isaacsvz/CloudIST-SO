#ifndef PARSER__H
#define PARSER__H

#include <stddef.h>

#include "datacenter.h"

typedef enum {
  CMD_DEFINE,
  CMD_RESERVE,
  CMD_EXECUTE,
  CMD_LIST,
  CMD_WAIT,
  CMD_HELP,
  CMD_EMPTY,
  CMD_INVALID,
  EOC // End of commands
} Command;

/**
 * Parses the given null-terminated string as an unsigned decimal integer.
 * The conversion succeeds only if the entire string is consumed and no
 * overflow or conversion error occurs.
 *
 * @param str Null-terminated string to convert.
 * @param out Pointer where the converted value will be stored.
 *
 * @return 0 if the conversion succeeds.
 * @return 1 otherwise.
 */
int parse_size_t_arg(const char *str, size_t *out);

/**
 * Parses the given null-terminated string as a floating-point number.
 * The conversion succeeds only if the entire string is consumed and no
 * overflow or conversion error occurs.
 *
 * @param str Null-terminated string to convert.
 * @param out Pointer where the converted value will be stored.
 *
 * @return 0 if the conversion succeeds.
 * @return 1 otherwise.
 */
int parse_double_arg(const char *str, double *out);

/**
 * Reads a line and returns the corresponding command.
 *
 * @param fd File descriptor to read from.
 * @return Command that was read.
 */
Command get_next_command(int fd);

/**
 * Parses a define command.
 *
 * @param fd File descriptor to read from.
 * @param vm Pointer where the VM type is stored.
 *
 * @return 0 on success
 * @return 1 on error.
 */
int parse_define(int fd, VMType *vm);

/**
 * @brief Parses a define command written in binary
 * 
 * @param fd 
 * @param vm_type 
 * @return int 
 */
int parse_define_bin(int fd, VMType *vm_type);

/**
 * Parses a reserve command.
 *
 * @param fd File descriptor to read from.
 * @param reservation Pointer where reservation data is stored.
 * @param max_pairs Max number of <VM_TYPE> <COUNT> that is going to be read.
 *
 * @return number of pairs read (0 pairs is returned for any error).
 */
size_t parse_reserve(int fd, Reservation *reservation, size_t max_pairs);


/**
 * @brief Parses a reserve command written in binary
 * 
 * @param fd 
 * @param reservation 
 * @return * int 
 */
int parse_reserve_bin(int fd, Reservation *reservation);


/**
 * Parses an execute command.
 *
 * @param fd File descriptor to read from.
 * @param id String where reservation id being executed is stored.
 *
 * @return 0 on success.
 * @return 1 on error.
 */
int parse_execute(int fd, char *id);

/**
 * @brief Parses an execute command written in binary
 * 
 * @param fd 
 * @param reservation_id 
 * @return int 
 */
int parse_execute_bin(int fd, char *reservation_id);

/**
 * Parses a wait command.
 *
 * @param fd File descriptor to read from.
 * @param delay Delay that will be applied.
 *
 * @return 0 on success.
 * @return 1 on error.
 */
int parse_wait(int fd, unsigned int *delay);

/**
 * @brief Receives a request to register message and fills out the respective
 *  fifo's name's. Returns client id
 * 
 * @param message 
 * @param fifo_pedido       
 * @param fifo_resposta 
 * @return int 
 */
int parse_register_message(char* message, char* fifo_pedido, char* fifo_resposta);

/**
 * @brief Converts the raw bytes from a pipe to a cloudIST command as a string
 * Really tricky function, make sure the message in the file is as expected according 
 * to the opcode
 * The bug might very well be here
 * @param opcode 
 * @param fd 
 * @param comando 
 */
int bytes_to_string_command(int fd, char *comando);

#endif // PARSER__H