/*
A program that reads items from STDIN, separated by spaces or newlines, and executes the
command specified in its arguments with those items as additional arguments.
*/
#include "syscall.h"
#include "string.h"

#define BUFSIZE 1024
#define CMDSIZE 128
#define MAXARGS 8
#define STDIN 0
#define STDOUT 1
#define CONSOLEOUT 2

void main(int argc, char * argv[]){
    if(argc < 2){
        printf("Usage: xargs <command>\n");
        return;
    }

    // read from stdin until EOF or newline
    char buf[BUFSIZE];
    int char_read = 0;
    char* curr = buf;
    int cmd_argc = 0;
    while(!cmd_argc){
        int bytes_read = _read(0, curr, BUFSIZE);  // read from STDIN
        if(bytes_read > 0){
            for(int i = 0; i < bytes_read; i++){
                if(curr[i] == '\n' || curr[i] == '\0' || curr[i] == '\r'){
                    cmd_argc = 1;
                    break;
                }
                char_read ++;
                if(char_read >= BUFSIZE - 1){
                    // prevent overflow
                    cmd_argc = 1;
                    break;
                }
            }
            curr += bytes_read;
        }
        
        if(bytes_read <= 0){
            // EOF or error
            break;
        }
    }
    buf[char_read] = '\0'; // null terminate the input
    char_read ++;
    // printf("Char read: %d\n", char_read);
    // printf("Read from STDIN: %s\n", buf);

    // parse buf into arguments
    cmd_argc = 1;
    char* cmd_argv[MAXARGS + 1];

    // check for mounting
    char cmd_buf[CMDSIZE];
    if(argv[1][0] == 'c' && argv[1][1] == '/'){
        cmd_argv[0] = argv[1];
    }
    else{
        // need to mount
        cmd_buf[0] = 'c';
        cmd_buf[1] = '/';
        for(int i = 0;; i++){
            if(i+2 >= CMDSIZE){
                printf("xargs: Err command name too long\n");
                return;
            }
            cmd_buf[i+2] = argv[1][i];
            if(argv[1][i] == '\0') break;
        }
        cmd_argv[0] = cmd_buf;
    }

    // copying the xargs command arguments
    while(cmd_argc < argc - 1){
        cmd_argv[cmd_argc] = argv[cmd_argc+1];
        cmd_argc++;
    }

    for(int i = 0; i < char_read;){
        while(buf[i] == ' '){
            buf[i] = '\0';
            i++;
        }
        if(buf[i] == '\n' || buf[i] == '\0' || buf[i] == '\r' || i >= char_read || cmd_argc >= MAXARGS){
            buf[i] = '\0';
            break;
        }
        cmd_argv[cmd_argc] = &buf[i];
        cmd_argc++;
        while(buf[i] != ' '){
            if(buf[i] == '\n' || buf[i] == '\0' || buf[i] == '\r' || i >= char_read){
                buf[i] = '\0';
                break;
            }
            i++;
        }
    }
    cmd_argv[cmd_argc] = NULL;

    // printf("Parsed %d arguments from STDIN\n", cmd_argc);
    // for(int i = 0; i < cmd_argc; i++){
    //     printf("Arg %d: $%s$\n", i, cmd_argv[i]);
    // }

    // execution
    int fd = _open(-1, cmd_argv[0]); // open command
    if(fd < 0){
        printf("xargs: Err cannot open command %s, error: %d\n", argv[1], fd);
        return;
    }

    int fork_code = _fork();
    if(fork_code < 0){
        printf("xargs: Err cannot fork for command %s, error: %d\n", argv[1], fork_code);
        return;
    }
    if(fork_code == 0){
        // child process
        _exec(fd, cmd_argc, cmd_argv);
        // if exec returns, there was an error
        printf("xargs: Err cannot exec command %s, error: %d\n", argv[1], fd);
        return;
    }
    // parent process
    _wait(0);

    return;
}