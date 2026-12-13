#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <curl/curl.h>

void lsh_loop(void);
char *lsh_read_line(void);
char **lsh_split_line(char *line);
int lsh_launch(char **args);
int lsh_execute(char **args);
int main(int argc, char **argv){
  // Load config files, if any.

  // "nish KNR a@b.com" ejecuta un solo comando y sale.
  if (argc > 1) {
    lsh_execute(argv + 1);
    return EXIT_SUCCESS;
  }

  // Run command loop.
  lsh_loop();

  // Perform any shutdown/cleanup.

  return EXIT_SUCCESS;
}
void lsh_loop(void){
  char *line;
  char **args;
  int status;

  do {
    printf("> ");
    line = lsh_read_line();
    args = lsh_split_line(line);
    status = lsh_execute(args);

    free(line);
    free(args);
  } while (status);
}
char *lsh_read_line(void){
  char *line = NULL;
  size_t bufsize = 0; // have getline allocate a buffer for us

  if (getline(&line, &bufsize, stdin) == -1){
    if (feof(stdin)) {
      exit(EXIT_SUCCESS);  // We recieved an EOF
    } else  {
      perror("readline");
      exit(EXIT_FAILURE);
    }
  }

  return line;
}
#define LSH_TOK_BUFSIZE 64
#define LSH_TOK_DELIM " \t\r\n\a"
char **lsh_split_line(char *line){
  int bufsize = LSH_TOK_BUFSIZE, position = 0;
  char **tokens = malloc(bufsize * sizeof(char*));
  char *token;

  if (!tokens) {
    fprintf(stderr, "lsh: allocation error\n");
    exit(EXIT_FAILURE);
  }

  token = strtok(line, LSH_TOK_DELIM);
  while (token != NULL) {
    tokens[position] = token;
    position++;

    if (position >= bufsize) {
      bufsize += LSH_TOK_BUFSIZE;
      tokens = realloc(tokens, bufsize * sizeof(char*));
      if (!tokens) {
        fprintf(stderr, "lsh: allocation error\n");
        exit(EXIT_FAILURE);
      }
    }

    token = strtok(NULL, LSH_TOK_DELIM);
  }
  tokens[position] = NULL;
  return tokens;
}
int lsh_launch(char **args){
  pid_t pid, wpid;
  int status;

  pid = fork();
  if (pid == 0) {
    // Child process
    if (execvp(args[0], args) == -1) {
      perror("lsh");
    }
    exit(EXIT_FAILURE);
  } else if (pid < 0) {
    // Error forking
    perror("lsh");
  } else {
    // Parent process
    do {
      wpid = waitpid(pid, &status, WUNTRACED);
    } while (!WIFEXITED(status) && !WIFSIGNALED(status));
  }

  return 1;
}
int lsh_cd(char **args);
int lsh_help(char **args);
int lsh_exit(char **args);
int lsh_list(char **args);
int lsh_cdmk(char **args);
int lsh_KNR(char **args);

/*
  List of builtin commands, followed by their corresponding functions.
 */
char *builtin_str[] = {
  "cd",
  "help",
  "exit",
  "list",
  "cdmk",
  "KNR"	  
};

int (*builtin_func[]) (char **) = {
  &lsh_cd,
  &lsh_help,
  &lsh_exit,
  &lsh_list,
  &lsh_cdmk,
  &lsh_KNR
};

int lsh_num_builtins() {
  return sizeof(builtin_str) / sizeof(char *);
}

/*
  Builtin function implementations.
*/
int lsh_cd(char **args){
  if (args[1] == NULL) {
    fprintf(stderr, "lsh: expected argument to \"cd\"\n");
  } else {
    if (chdir(args[1]) != 0) {
      perror("lsh");
    }
  }
  printf("%s\n", args[1]);
  return 1;
}
// Uso: KNR destinatario@dominio.com [archivo...]
int lsh_KNR(char **args){
  const char *url = getenv("NISH_SMTP_URL");   // ej: smtps://smtp.gmail.com:465
  const char *user = getenv("NISH_SMTP_USER");
  const char *pass = getenv("NISH_SMTP_PASS"); // contraseña de aplicación
  if (!args[1] || !url || !user || !pass) {
    fprintf(stderr, "Uso: KNR <destinatario> [archivo...]\n"
                    "Requiere NISH_SMTP_URL, NISH_SMTP_USER y NISH_SMTP_PASS\n");
    return 1;
  }

  for (int i = 2; args[i]; i++) {
    struct stat st;
    if (stat(args[i], &st) != 0 || !S_ISREG(st.st_mode) || access(args[i], R_OK) != 0) {
      fprintf(stderr, "lsh: no se puede adjuntar \"%s\"\n", args[i]);
      return 1;
    }
  }

  char path[] = "/tmp/nish_XXXXXX";
  int fd = mkstemp(path);
  if (fd == -1) {
    perror("lsh");
    return 1;
  }
  dprintf(fd, "Asunto: \n\n"); // plantilla que se ve en el editor
  close(fd);
  char *editor = getenv("EDITOR");
  char *edit_args[] = { editor ? editor : "vim", path, NULL };
  lsh_launch(edit_args);

  // El mensaje completo: cabeceras + lo escrito en el editor.
  FILE *text = fopen(path, "r");
  char *mensaje = NULL;
  size_t largo = 0;
  FILE *body = open_memstream(&mensaje, &largo);
  struct curl_slist *headers = NULL;
  int c, escrito = 0;
  if (text && body) {
    char *line = NULL, *subject = NULL, *para = NULL, *de = NULL;
    size_t cap = 0, n;
    const char *asunto = "";
    if (getline(&line, &cap, text) != -1 && strncmp(line, "Asunto:", 7) == 0) {
      line[strcspn(line, "\r\n")] = '\0';
      asunto = line + 7 + strspn(line + 7, " \t");
    } else {
      rewind(text); // borraron la línea del asunto: todo es mensaje
    }

    FILE *h = open_memstream(&subject, &n);
    fputs("Subject: ", h);
    if (*asunto) {
      // RFC 2047 para que las tildes lleguen bien.
      // shortcut: una sola palabra codificada; dividirla si un cliente corta asuntos largos.
      fputs("=?UTF-8?Q?", h);
      for (const unsigned char *p = (const unsigned char *)asunto; *p; p++)
        fprintf(h, "=%02X", *p);
      fputs("?=", h);
    }
    fclose(h);
    h = open_memstream(&para, &n); fprintf(h, "To: %s", args[1]); fclose(h);
    h = open_memstream(&de, &n); fprintf(h, "From: %s", user); fclose(h);
    headers = curl_slist_append(headers, para);
    headers = curl_slist_append(headers, de);
    headers = curl_slist_append(headers, subject);
    free(para); free(de); free(subject); free(line);

    int primero = 1;
    while ((c = fgetc(text)) != EOF) {
      if (primero && c == '\n') { primero = 0; continue; } // línea en blanco separadora
      primero = 0;
      if (!isspace(c)) escrito = 1;
      fputc(c, body);
    }
  }
  if (text) fclose(text);
  if (body) fclose(body);
  unlink(path);
  if (!escrito) {
    fprintf(stderr, "Mensaje vacío, no se envía nada.\n");
    curl_slist_free_all(headers);
    free(mensaje);
    return 1;
  }

  CURL *curl = curl_easy_init();
  if (curl) {
    curl_mime *mime = curl_mime_init(curl);
    curl_mimepart *part = curl_mime_addpart(mime);
    CURLcode res = curl_mime_data(part, mensaje, largo);
    curl_mime_type(part, "text/plain; charset=UTF-8");
    for (int i = 2; args[i] && res == CURLE_OK; i++) {
      part = curl_mime_addpart(mime);
      res = curl_mime_filedata(part, args[i]);
      curl_mime_encoder(part, "base64");
    }

    struct curl_slist *to = curl_slist_append(NULL, args[1]);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERNAME, user);
    curl_easy_setopt(curl, CURLOPT_PASSWORD, pass);
    curl_easy_setopt(curl, CURLOPT_USE_SSL, (long)CURLUSESSL_ALL);
    curl_easy_setopt(curl, CURLOPT_MAIL_FROM, user);
    curl_easy_setopt(curl, CURLOPT_MAIL_RCPT, to);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
    curl_easy_setopt(curl, CURLOPT_CRLF, 1L); // SMTP exige \r\n

    if (res == CURLE_OK) res = curl_easy_perform(curl);
    if (res != CURLE_OK)
      fprintf(stderr, "Error al enviar correo: %s\n", curl_easy_strerror(res));
    else
      printf("Correo enviado correctamente.\n");
    curl_slist_free_all(to);
    curl_mime_free(mime);
  } else {
    fprintf(stderr, "lsh: no se pudo preparar el correo\n");
  }
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  free(mensaje);
  return 1;
}
int lsh_list(char **args){
const char *path = args[1] ? args[1] : ".";
DIR *dir = opendir(path);
if (!dir){
perror("lsh");
return 1;
   }
struct dirent *entry;
while ((entry = readdir(dir)) != NULL){
if (entry->d_name[0] == '.') continue;
printf("%s\n", entry->d_name);
   }
closedir(dir);
return 1;
}
int lsh_cdmk(char **args){
  if (args[1] == NULL){
  fprintf(stderr, "Se esperaba argumento para \"cdmk\"\n");
  return 1;
  }
  if (mkdir(args[1], 0755) != 0 && EEXIST){
  perror("lsh: cdmk");
  return 1;
  }
  if (chdir(args[1]) != 0){
  perror("lsh: cdmk");
  return 1;
  }
  printf("%s\n", args[1]);
  return 1;
}
int lsh_help(char **args){
  int i;
  printf("Nicolas Manriquez's LSH\n");
  printf("Type program names and arguments, and hit enter.\n");
  printf("The following are built in:\n");

  for (i = 0; i < lsh_num_builtins(); i++) {
    printf("  %s\n", builtin_str[i]);
  }

  printf("Use the man command for information on other programs.\n");
  return 1;
}

int lsh_exit(char **args){
  return 0;
}
int lsh_execute(char **args){
  int i;

  if (args[0] == NULL) {
    // An empty command was entered.
    return 1;
  }

  for (i = 0; i < lsh_num_builtins(); i++) {
    if (strcmp(args[0], builtin_str[i]) == 0) {
      return (*builtin_func[i])(args);
    }
  }

  return lsh_launch(args);
}
