#include "parser.h"

#include <ctype.h>
#include <math.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <stddef.h>

#include "constants.h"
#include "datacenter.h"

/**
 * Skip spaces until finding a non-space character.
 *
 * @param fd File descriptor to read from.
 * @param first Pointer where the firsy non-space character is stored.
 *
 * @return 0 on success.
 * @return -1 on failure.
 */
static int skip_spaces(int fd, char *first)
{
  ssize_t bytes_read = 0;
  char ch;

  while (1)
  {
    bytes_read = read(fd, &ch, 1);

    if (bytes_read <= 0)
      return -1;

    if (ch != ' ')
    {
      *first = ch;
      break;
    }
  }
  return 0;
}

/**
 * Reads a string from a file descriptor.
 *
 * Stops when a space or newline is found.
 *
 * @param fd File descriptor to read from.
 * @param buffer Buffer to read into.´
 * @param max Max bytes to read.
 * @param delimiter Pointer where the terminating character is stored.
 *
 * @return 0 on success.
 * @return -1 on error or EOF.
 */
static int read_string(int fd, char *buffer, size_t max, char *delimiter)
{
  char ch;
  size_t i = 0;

  if (skip_spaces(fd, &ch) != 0)
  {
    return -1;
  }

  while (1)
  {
    if (ch == ' ' || ch == '\n')
    {
      *delimiter = ch;
      break;
    }

    if (i >= max - 1)
    {
      return -1;
    }

    buffer[i++] = ch;

    if (read(fd, &ch, 1) != 1)
    {
      *delimiter = '\0';
      break;
    }
  }

  buffer[i] = '\0';

  return 0;
}

/**
 * Reads a size_t value from a file descriptor.
 *
 * Reads characters until a non-digit or EOF is found and converts them to a
 * size_t.
 *
 * @param fd File descriptor to read from.
 * @param value Pointer where the value is stored.
 * @param delimiter Pointer where the terminating character is stored.
 *
 * @return 0 on success.
 * @return 1 if the value exceeds SIZE_MAX.
 * @return -1 on error.
 */
static int read_size_t(int fd, size_t *value, char *delimiter)
{
  char buf[32];
  size_t i = 0;
  char ch;

  if (skip_spaces(fd, &ch) != 0)
  {
    return -1;
  }

  while (1)
  {
    if (ch < '0' || ch > '9')
    {
      *delimiter = ch;
      break;
    }

    if (i >= sizeof(buf) - 1)
    {
      return -1;
    }

    buf[i++] = ch;

    if (read(fd, &ch, 1) != 1)
    {
      *delimiter = '\0';
      break;
    }
  }

  if (i == 0)
  {
    return -1;
  }

  buf[i] = '\0';

  errno = 0;
  char *end;
  unsigned long long tmp = strtoull(buf, &end, 10);

  if (errno != 0 || *end != '\0' || tmp > SIZE_MAX)
  {
    return -1;
  }

  *value = (size_t)tmp;

  return 0;
}

/**
 * Reads a floating-point value from a file descriptor.
 *
 * Skips leading spaces, reads the next token until a space, newline or EOF,
 * and converts it to a double.
 *
 * @param fd File descriptor to read from.
 * @param value Pointer where the parsed value will be stored.
 * @param delimiter Pointer where the terminating character is stored.
 *
 * @return 0 on success.
 * @return -1 if no valid floating-point value could be read.
 */
static int read_double(int fd, double *value, char *delimiter)
{
  char buffer[64];

  if (read_string(fd, buffer, sizeof(buffer), delimiter) != 0)
    return -1;

  errno = 0;
  char *endptr;

  *value = strtod(buffer, &endptr);

  if (errno != 0 || *endptr != '\0')
    return -1;

  return 0;
}

/**
 * Parses a resource specification.
 *
 * Reads three size_t values representing RAM, disk and cores.
 *
 * @param fd File descriptor to read from.
 * @param resources Pointer where the resources are stored.
 * @param delimiter Pointer where the terminating character is stored.
 *
 * @return 0 on success.
 * @return -1 on error.
 */
static int parse_resources(int fd, Resources *resources, char *delimiter)
{
  if (read_size_t(fd, &resources->ram, delimiter) != 0 || *delimiter != ' ')
  {
    return -1;
  }

  if (read_size_t(fd, &resources->disk, delimiter) != 0 || *delimiter != ' ')
  {
    return -1;
  }

  if (read_double(fd, &resources->cpu, delimiter) != 0 || resources->cpu <= 0.0)
  {
    return -1;
  }

  return 0;
}

/**
 * Discards the remaining characters of the current line.
 *
 * Reads and ignores characters until a newline is found.
 *
 * @param fd File descriptor to read from.
 * @param last_char Last character read from fd.
 */
static void cleanup(int fd, char last_char)
{
  char ch;

  // Parser consumes delimiters so we do this safe check.
  if (last_char == '\n' || last_char == '\0')
  {
    return;
  }

  while (read(fd, &ch, 1) == 1 && ch != '\n')
    ;
}

/**
 * Converts a character into a command.
 *
 * @param ch Character representing a command.
 *
 * @return The corresponding command.
 * @return CMD_INVALID if the character is not a command.
 */
static Command char_to_command(char ch)
{
  switch (ch)
  {
  case 'D':
    return CMD_DEFINE;
  case 'R':
    return CMD_RESERVE;
  case 'A':
    return CMD_EXECUTE;
  case 'E':
    return CMD_WAIT;
  case 'L':
    return CMD_LIST;
  case 'H':
    return CMD_HELP;
  default:
    return CMD_INVALID;
  }
}

static int command_has_arguments(Command command)
{
  return command != CMD_LIST && command != CMD_HELP;
}

/**
 * Checks if the delimiter after a command is valid.
 *
 * @param command Command being checked.
 * @param delimiter Character after the command.
 *
 * @return 0 if valid.
 * @return -1 otherwise.
 */
static int validate_command_delimiter(Command command, char delimiter)
{
  if (command_has_arguments(command))
  {
    return delimiter == ' ' ? 0 : -1;
  }

  return (delimiter == '\n' || delimiter == '\0') ? 0 : -1;
}

int parse_size_t_arg(const char *str, size_t *out)
{
  char *end;
  errno = 0;

  if (str == NULL || str[0] == '\0' || str[0] == '-')
    return 1;

  unsigned long long value = strtoull(str, &end, 10);

  if (errno != 0 || *end != '\0')
    return 1;

  *out = (size_t)value;
  return 0;
}

int parse_double_arg(const char *str, double *out)
{
  char *end;
  errno = 0;

  double value = strtod(str, &end);

  if (errno != 0 || *end != '\0')
    return 1;

  *out = value;
  return 0;
}

Command get_next_command(int fd)
{
  char ch;
  char delimiter;

  if (read(fd, &ch, 1) != 1)
  {
    return EOC;
  }

  if (ch == '#')
  {
    cleanup(fd, ch);
    return CMD_EMPTY;
  }

  if (ch == '\n')
  {
    return CMD_EMPTY;
  }

  Command command = char_to_command(ch);

  if (command == CMD_INVALID)
  {
    cleanup(fd, ch);
    return CMD_INVALID;
  }

  ssize_t bytes = read(fd, &delimiter, 1);

  if (bytes == 0)
  {
    delimiter = '\0';
  }
  else if (bytes < 0)
  {
    return CMD_INVALID;
  }

  if (validate_command_delimiter(command, delimiter) != 0)
  {
    cleanup(fd, delimiter);
    return CMD_INVALID;
  }

  return command;
}

int parse_define(int fd, VMType *vm)
{
  char delimiter;
  VMType tmp;

  // Parse VM id.
  if (read_string(fd, tmp.id, MAX_STRING_SIZE, &delimiter) != 0 || delimiter != ' ')
  {
    cleanup(fd, delimiter);
    return 1;
  }

  // Parse input folder.
  if (read_string(fd, tmp.input_folder, MAX_PATH_SIZE, &delimiter) != 0 || delimiter != ' ')
  {
    cleanup(fd, delimiter);
    return 1;
  }

  // Parse executable file.
  if (read_string(fd, tmp.exec_path, MAX_PATH_SIZE, &delimiter) != 0 || delimiter != ' ')
  {
    cleanup(fd, delimiter);
    return 1;
  }

  // Parse VM resourcws.
  if (parse_resources(fd, &tmp.required, &delimiter) != 0 || (delimiter != '\n' && delimiter != '\0'))
  {
    cleanup(fd, delimiter);
    return 1;
  }

  *vm = tmp;
  return 0;
}

int parse_define_bin(int fd, VMType *vm_type) {
    VMType tmp = {0};

    if (read_all(fd, tmp.id, MAX_STRING_SIZE) != 0) return 1;
    if (read_all(fd, tmp.input_folder, MAX_PATH_SIZE) != 0) return 1;
    if (read_all(fd, tmp.exec_path, MAX_PATH_SIZE) != 0) return 1;
    if (read_all(fd, &tmp.required.ram, sizeof(size_t)) != 0) return 1;
    if (read_all(fd, &tmp.required.disk, sizeof(size_t)) != 0) return 1;
    if (read_all(fd, &tmp.required.cpu, sizeof(double)) != 0) return 1;

    // garantir que as strings acabam em '\0'
    tmp.id[MAX_STRING_SIZE - 1] = '\0';
    tmp.input_folder[MAX_PATH_SIZE - 1] = '\0';
    tmp.exec_path[MAX_PATH_SIZE - 1] = '\0';

    *vm_type = tmp;
    return 0;
}

size_t parse_reserve(int fd, Reservation *reservation, size_t max_pairs)
{
  char delimiter;
  Reservation tmp = {0};

  // Parse reservation id
  if (read_string(fd, tmp.id, MAX_STRING_SIZE, &delimiter) != 0 || delimiter != ' ')
  {
    cleanup(fd, delimiter);
    return 0;
  }

  // Parse VM type and Number of VMs being reserved pairs.
  tmp.items_count = 0;
  while (tmp.items_count < max_pairs)
  {
    if (read_string(fd, tmp.items[tmp.items_count].vm_type_id, MAX_STRING_SIZE, &delimiter) != 0 || delimiter != ' ')
    {
      cleanup(fd, delimiter);
      return 0;
    }

    if (read_size_t(fd, &tmp.items[tmp.items_count].amount, &delimiter) != 0)
    {
      cleanup(fd, delimiter);
      return 0;
    }

    if (read_size_t(fd, &tmp.items[tmp.items_count].server_id, &delimiter) != 0)
    {
      cleanup(fd, delimiter);
      return 0;
    }

    tmp.items_count++;

    // Check if pairs ended.
    if (delimiter == '\n' || delimiter == '\0')
    {
      break;
    }
  }

  if (tmp.items_count == max_pairs && delimiter != '\n' && delimiter != '\0')
  {
    cleanup(fd, delimiter);
    return 0;
  }

  *reservation = tmp;
  return reservation->items_count;
}

int parse_reserve_bin(int fd, Reservation *reservation) {
    Reservation tmp = {0};

    if (read_all(fd, tmp.id, MAX_STRING_SIZE) != 0) return 1;
    if (read_all(fd, &tmp.items_count, sizeof(size_t)) != 0) return 1;

    if (tmp.items_count == 0 || tmp.items_count > MAX_RESERVATIONS_ITEMS)
        return 1;

    for (size_t i = 0; i < tmp.items_count; i++) {
        if (read_all(fd, tmp.items[i].vm_type_id, MAX_STRING_SIZE) != 0) return 1;
        if (read_all(fd, &tmp.items[i].amount, sizeof(size_t)) != 0) return 1;
        if (read_all(fd, &tmp.items[i].server_id, sizeof(size_t)) != 0) return 1;
    }

    // garantir que as strings acabam em '\0', venha o que vier do pipe
    tmp.id[MAX_STRING_SIZE - 1] = '\0';
    for (size_t i = 0; i < tmp.items_count; i++)
        tmp.items[i].vm_type_id[MAX_STRING_SIZE - 1] = '\0';

    *reservation = tmp;
    return 0;
}

int parse_execute(int fd, char *id)
{
  char delimiter;
  char buf[MAX_STRING_SIZE];

  if (read_string(fd, buf, MAX_STRING_SIZE, &delimiter) != 0 || (delimiter != '\n' && delimiter != '\0'))
  {
    cleanup(fd, delimiter);
    return 1;
  }

  strncpy(id, buf, MAX_STRING_SIZE);
  return 0;
}

int parse_execute_bin(int fd, char *reservation_id) {
    char tmp[MAX_STRING_SIZE];

    if (read_all(fd, tmp, MAX_STRING_SIZE) != 0) return 1;
    tmp[MAX_STRING_SIZE - 1] = '\0';

    strcpy(reservation_id, tmp);
    return 0;
}

int parse_wait(int fd, unsigned int *delay)
{
  char delimiter;
  size_t tmp;

  if (read_size_t(fd, &tmp, &delimiter) != 0 || (delimiter != '\n' && delimiter != '\0'))
  {
    cleanup(fd, delimiter);
    return 1;
  }

  *delay = (unsigned int)tmp;
  return 0;
}

int parse_register_message(char* message, char* fifo_pedido, char* fifo_resposta){
  int i = 0;
  //searches for beginning of request's pipe name
  while(message[i] != ' ') i++;
  i++;
  //copies it
  int j = 0;
  while(message[i] != ' '){
    fifo_pedido[j] = message[i];
    i++;
    j++;
  }
  fifo_pedido[j] = '\0';
  
  //searches for beginning of replies's pipe name
  while(message[i] != ' ') i++;
  i++;
  //copies it
  j = 0;
  while(message[i] != ' '){
    fifo_resposta[j] = message[i];
    i++;
    j++;
} 
fifo_resposta[j] = '\0';

//client id
i++;
return message[i] - '0';
}

int bytes_to_int(int fd){

  int num;
  size_t restantes = sizeof(int);
  char *p = (char *)&num;
  while (restantes > 0) {
      ssize_t n = read(fd, p, restantes);
      if (n < 0) {
          if (errno == EINTR) continue;
          return -1; // erro de leitura
      }
      if (n == 0) {
          return 0; // EOF antes de completar o int
      }
      p += (size_t)n;
      restantes -= (size_t)n;
  }
  return num;
}

int bytes_to_size_t(int fd, size_t *out) {
    size_t val;
    size_t restantes = sizeof(size_t);
    char *p = (char *)&val;

    while (restantes > 0) {
        ssize_t n = read(fd, p, restantes);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1; // erro de leitura
        }
        if (n == 0) {
            return 0; // EOF antes de completar o size_t
        }
        p += (size_t)n;
        restantes -= (size_t)n;
    }

    *out = val;
    return 1; // leu exatamente sizeof(size_t) bytes
}

int bytes_to_double(int fd, double *out) {
    double val;
    size_t restantes = sizeof(double);
    char *p = (char *)&val;

    while (restantes > 0) {
        ssize_t n = read(fd, p, restantes);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1; // erro de leitura
        }
        if (n == 0) {
            return 0; // EOF antes de completar o double
        }
        p += (size_t)n;
        restantes -= (size_t)n;
    }

    *out = val;
    return 1; // leu exatamente sizeof(double) bytes
}

int bytes_to_string_sword(int fd, char *string){
  char character;
  int i = 0;
  ssize_t ret;
  
  int useful_bytes_read = 0;
  while(i < MAX_STRING_SIZE -1){
    ret = read(fd, &character, 1);
    if(ret == 0) break; //fechou o pipe
    if(ret < 1) return -1; //erro no read
    if(character == '\0') break;
    string[i] = character;
    useful_bytes_read++;
    i++;
  }
  string[i] = '\0';

  //clear os 0's restantes
  for(int j = 0; j < MAX_STRING_SIZE - useful_bytes_read - 1; j++){
    ret = read(fd, &character, 1);
    if(ret < 1) return -1; //erro no read
  }

  return 0;
}

int bytes_to_string_bword(int fd, char *string){
  char character;
  int i = 0;
  ssize_t ret;
  
  int useful_bytes_read = 0;
  while(i < MAX_PATH_SIZE -1){
    ret = read(fd, &character, 1);
    if(ret == 0) break; //fechou o pipe
    if(ret < 1) return -1; //erro no read
    if(character == '\0') break;
    string[i] = character;
    useful_bytes_read++;
    i++;
  }
  string[i] = '\0';

  //clear os 0's restantes
  for(int j = 0; j < MAX_PATH_SIZE - useful_bytes_read - 1; j++){
    ret = read(fd, &character, 1);
    if(ret < 1) return -1; //erro no read
  }

  return 0;
}


int bytes_to_string_command(int fd, char *comando){
  char opcode;
  ssize_t ret = (ssize_t)read(fd, &opcode, sizeof(char));
  if(ret < 1) return -1; //erro no read
  switch(opcode){
    case '1': {
      /*
      aqui não é exatamente "command" mas sim "to_string" 
      para depois a main fazer o parse e usar as pipes dadas
      */
      char pipe_pedidos[MAX_STRING_SIZE];
      char pipe_respostas[MAX_STRING_SIZE];
      if((bytes_to_string_sword(fd, pipe_pedidos)) < 0) return -1;
      if((bytes_to_string_sword(fd, pipe_respostas)) < 0) return -1;
      int client_id = bytes_to_int(fd);
      if(client_id <= 0) return -1;
      char string[MAX_STRING_SIZE*4];
      snprintf(string, MAX_STRING_SIZE*4, "1 %s %s %d", pipe_pedidos, pipe_respostas, client_id);
      strcpy(comando, string);
      break;
    }
    case '2': {break;}
    case '3': {
      char type_id[MAX_PATH_SIZE];
      char input_folder[MAX_PATH_SIZE];
      char exec_path[MAX_PATH_SIZE];
      size_t ram;
      size_t disk;
      double cpu;
      if((bytes_to_string_bword(fd, type_id)) < 0) return -1;
      if((bytes_to_string_bword(fd, input_folder)) < 0) return -1;
      if((bytes_to_string_bword(fd, exec_path)) < 0) return -1;
      if((bytes_to_size_t(fd, &ram)) < 0) return -1;
      if((bytes_to_size_t(fd, &disk)) < 0) return -1;
      if((bytes_to_double(fd, &cpu)) < 0) return -1;

      char string[MAX_STRING_SIZE*4];
      snprintf(string, MAX_PATH_SIZE*4, "D %s %s %s %zu %zu %.2f", 
          type_id, input_folder, exec_path, ram, disk, cpu);
      strcpy(comando, string);

      break;
    }
    case '4': {
      char res_id[MAX_STRING_SIZE];
      size_t items_count = 0;
      char current_item[MAX_STRING_SIZE*2];
      char current_vmtype[MAX_STRING_SIZE];
      size_t current_amount;
      size_t current_server_id;
      char str[MAX_PATH_SIZE * 2] = "";
      size_t cap = sizeof(str);
  
      if((bytes_to_string_sword(fd, res_id)) < 0) return -1;
      snprintf(str, cap, "R %s", res_id);

      if((bytes_to_size_t(fd, &items_count)) <= 0) return -1;

      for(size_t i = 0; i < items_count; i++){
        if((bytes_to_string_sword(fd, current_vmtype)) < 0) return -1;
        if((bytes_to_size_t(fd, &current_amount)) <= 0) return -1;
        if((bytes_to_size_t(fd, &current_server_id)) <= 0) return -1;
        snprintf(current_item, MAX_STRING_SIZE*2, "%s %zu %zu", 
              current_vmtype, current_amount, current_server_id);
        //concatenar a string atual ao novo item
        size_t used = strlen(str);
        if (used + 1 >= cap) break;
        strncat(str, " ", cap - used - 1);
        used = strlen(str);

        if (used + 1 < cap) {
            strncat(str, current_item, cap - used - 1);
        }
      }
      snprintf(comando, MAX_PATH_SIZE*4, "%s", str);
      break;
    }
    case '5': {
      char res_id[MAX_STRING_SIZE];
      if(bytes_to_string_sword(fd, res_id) < 0) return -1;
      char string[MAX_STRING_SIZE*4];
      snprintf(string, MAX_STRING_SIZE*4, "A %s", res_id);
      strcpy(comando, string);
      break;
    }
  }
  return 0;
}