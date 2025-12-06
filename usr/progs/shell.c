#include "syscall.h"
#include "string.h"
#include "shell.h"

#define BUFSIZE 1024
#define MAXARGS 8
#define EXEC_FD 3
#define PIPE_START_FD 4

// helper function for parser
char* find_terminator(char* buf) {
	char* p = buf;
	while(*p) {
		switch(*p) {
			case ' ':
			case '\0':
			case FIN:
			case FOUT:
			case PIPE:
				return p;
			default:
				p++;
				break;
		}
	}
	return p;
}

int mount(char* buf, size_t bufsize){
	// add 'c/' to the front of command in buf if not present
	size_t buf_len = strlen(buf)+1;
	if(buf_len + 2 >= bufsize) return -1; // not enough space
	int mount_needed = 1;
	for(int i = 0; i < bufsize; i++){
		if(buf[i] == '\0') break;
		while(buf[i] == ' ') i++;
		if(buf[i] == '|'){
			mount_needed = 1;
			continue;;
		}

		if(buf[i] == '<' || buf[i] == '>'){
			continue;
		}

		if(mount_needed == 0) continue;
		if(buf[i] == 'c' && buf[i + 1] == '/'){
			// already mounted
			mount_needed = 0;
			continue;
		}
		else{
			// need to mount
			for(int j = buf_len-1; j >= i; j--){
				//move all the char to the end
				buf[j + 2] = buf[j];
			}

			buf_len += 2;
			// insert the string
			buf[i] = 'c';
			buf[i + 1] = '/';
			i += 2;
			mount_needed = 0;
		}
	}
	return 0;
}

int parse(char* buf, char** argv, int* cmd_type, int eos_flag) {
	// FIXME
	// each time return a command unit
	// each command can contain at most MAXARGS arguments, if exceed, ignore the rest
	// buf is the buffer to parse
	// argv is the array to store the arguments
	// next_buf is the pointer to the end of this parsed command unit
	// note: command char, i.e. "|", "<", ">" and "\0" are not stored in argv and not counted in argc
	// when eos_flag is set, add '\0' at the end of each argument, this is not recoverable
	int argc = 0;
	*cmd_type = 0; // 0: unused, 1: command, 2: pipe, 3: fin, 4: fout
	char* curr = buf;

	for(;;){
		while(*curr == ' ') curr ++;
		if(*curr == '\0') break;

		// a word detected
		switch (*curr)
		{
			case FIN:
				if(*cmd_type == 0){
					*cmd_type = 3;
					//read the next argument and return
					curr ++;
					while(*curr == ' ')curr ++;
					if(*curr == '\0' || *curr == FIN || *curr == FOUT || *curr == PIPE) return -1;
					argv[argc] = curr;
					argc ++;
					if(eos_flag){
						// find the end of this argument and add '\0'
						curr = find_terminator(curr);
						*curr = '\0';
					}
					argv[argc] = NULL;
					return argc;
				}
				else{
					//end = curr;
					argv[argc] = NULL;
					return argc; // end of this command unit
				}
			
			case FOUT:
				if(*cmd_type == 0){
					*cmd_type = 4;
					//read the next argument and return
					curr ++;
					while(*curr == ' ') curr ++;
					if(*curr == '\0' || *curr == FIN || *curr == FOUT || *curr == PIPE) return -1;
					argv[argc] = curr;
					argc ++;
					if(eos_flag){
						// find the end of this argument and add '\0'
						curr = find_terminator(curr);
						*curr = '\0';
					}
					argv[argc] = NULL;
					return argc;
				}
				else{
					argv[argc] = NULL;
					return argc; // end of this command unit
				}

			case PIPE:
				if(*cmd_type == 0)	*cmd_type = 2; // pipe
				else{
					argv[argc] = NULL;
					return argc; // end of this command unit
				}
				curr ++;
				continue;

			default:
				if(*cmd_type == 0) *cmd_type = 1; // command or argument
				break;
		}

		argv[argc] = curr;
		argc ++;
		// while(*curr != ' ' && *curr != '\0') curr++;
		curr = find_terminator(curr);
		if(*curr == '\0') break;
		if(eos_flag){
			*curr = '\0';
			curr ++;
		}
		if(argc >= 8) break; // reach max args
	}

	argv[argc] = NULL;
	return argc;
}

int main()
{
   char buf[BUFSIZE];
	int argc;
	char* argv[MAXARGS + 1];
	

  	_open(CONSOLEOUT, "dev/uart1");		// console device
	_close(STDIN);              		// close any existing stdin
	_uiodup(CONSOLEOUT, STDIN);      	// stdin from console
	_close(STDOUT);              		// close any existing stdout
	_uiodup(CONSOLEOUT, STDOUT);     	// stdout to console

	printf("Starting 391 Shell\n");
 
	for (;;)
	{
		// Clean up buffer
		for(int i = 0; i < BUFSIZE; i++) buf[i] = 0;
		// reset stdin and stdout to console
		_close(STDIN);
		_uiodup(CONSOLEOUT, STDIN);
		_close(STDOUT);
		_uiodup(CONSOLEOUT, STDOUT);

		printf("LUMON OS> ");
		getsn(buf, BUFSIZE - 1);

		if (0 == strcmp(buf, "exit"))
		_exit();

		// FIXME
		// Call your parse function and exec the user input
		mount(buf, BUFSIZE);
		//printf("Mounted command: %s\n", buf);

		int cmd_type = 0;
		int cmd_cnt = 0;
		char* curr = buf;
		for(;;){
			argc = parse(curr, argv, &cmd_type, 0);
			if(argc == 0) break; // no more command units to parse
			if(argc < 0){
				break;
			}
			curr = find_terminator(argv[argc - 1]);
			curr ++;

			if(cmd_type == 1 || cmd_type == 2){
				cmd_cnt ++;
			}

			// display parsed result
			// printf("Parsed command unit (type %d): ", cmd_type);
			// for(int i = 0; i < argc; i++){
			// 	printf("%s ", argv[i]);
			// }
			// printf("\n");
		}
		
		if(argc < 0){
			printf("Error: invalid command\n");
			continue;
		}

		// redirection must be handled first
		int fin_found = 0;
		int fout_found = 0;
		curr = buf;
		for(;;){
			argc = parse(curr, argv, &cmd_type, 0);
			if(argc == 0) break; // no more command units to parse
			curr = find_terminator(argv[argc - 1]);

			if(cmd_type == 3){
				// fin redirection
				if(fin_found == 0){
					// temprorary set the the end of argument to '\0' for open usage
					char prev = *curr;
					*curr = '\0';
					fin_found = 1;
					// _print("Redirecting input ");
					// _print(argv[0]);
					// _print("...\n");
					_close(STDIN);
					if(_open(STDIN, argv[0]) < 0) {
						// recover
						*curr = prev;
						_close(STDIN);
						_uiodup(CONSOLEOUT, STDIN);
						printf("Error: cannot open input file %s\n", argv[0]);
						fin_found = -2;
						break;
					}
					// recover
					*curr = prev;
				}
				else{
					fin_found = -1;
					break;
				}
			}

			if(cmd_type == 4){
				// fout redirection
				if(fout_found == 0){
					// temprorary set the the end of argument to '\0' for open usage
					char prev = *curr;
					*curr = '\0';
					fout_found = 1;
					// _print("Redirecting output ");
					// _print(argv[0]);
					// _print("...\n");
					_close(STDOUT);

					int open_ret = _open(STDOUT, argv[0]);
					if(open_ret < 0) {
						if(open_ret == -6){
							_fscreate(argv[0]);
							_close(STDOUT);
							_open(STDOUT, argv[0]);
						}
						else{
							// recover
							*curr = prev;
							_close(STDOUT);
							_uiodup(CONSOLEOUT, STDOUT);
							printf("Error: cannot open output file %s\n", argv[0]);
							fout_found = -2;
							break;
						}
					}
					// recover
					*curr = prev;
				}
				else{
					fout_found = -1;
					break;
				}
			}
		}

		if(fin_found < 0 || fout_found < 0){
			if(fin_found == -1 || fout_found == -1)	printf("Error: multi redirections\n");
			_close(STDIN);
			_uiodup(CONSOLEOUT, STDIN);
			_close(STDOUT);
			_uiodup(CONSOLEOUT, STDOUT);
			continue;
		}

		// handle pipe
		// pipe overview:
		// infile -> cmd1 -> cmd2 -> ... -> cmdn -> outfile
		// fork will follow the order of commands
		// each pipe will need one pipe, i.e. 2 descriptors
		// operation:
		// 1. create pipes at PIPE_START_FD, PIPE_START_FD+1
		// 2. fork each command
		// 3. in each child process, set up stdin and stdout according to pipe
		// 3. in parent process, close pipes
		// 4. in each chile process exec command
		// 4. in parent process, wait for all children to exit

		// fork each command
		// use pipe_flag to mark one after the last pipe fd
		// use pipe_flag_2 to mark the current pipe fd
		// define current pipe: cmd_1 | cmd_2 | cmd_3
		// the first pipe is the current pipe for cmd_1
		// the second pipe is the current pipe for cmd_2

		int pipe_flag = PIPE_START_FD;
		int pipe_flag_2 = pipe_flag + 1;
		int cmd_forked = 0;
		curr = buf;
		for(;;){
			argc = parse(curr, argv, &cmd_type, 1);
			if(argc == 0) break; // no more command units to parse
			curr = find_terminator(argv[argc - 1]);
			curr ++;

			if(cmd_type == 3 || cmd_type ==4) continue; // redirection already handled

			cmd_cnt --;
			if(cmd_cnt > 0){
				// pipe is needed
				// _print("piping for command ");
				// _print(argv[0]);
				// _print("...\n");
				_close(pipe_flag);
				_close(pipe_flag_2);
				if(_pipe(&pipe_flag, &pipe_flag_2) != 0){
					printf("Error: pipe open failed command %s\n", argv[0]);
					break;
				}
			}

			_close(EXEC_FD);
			int fd = _open(EXEC_FD, argv[0]);
			if(fd < 0){
				_close(EXEC_FD);
				printf("Error: cannot open command %s, error: %d\n", argv[0], fd);
				continue;
			}

			int fork_code = _fork();
			if(fork_code < 0){
				_close(EXEC_FD);
				printf("Error:fork error at command %s, error: %d\n", argv[0], fork_code);
				continue;
			}
			cmd_forked ++;
			if(fork_code == 0){
				// child process
				// set up stdin and stdout
				// stdin fd is pipe_flag-1 if pipe_flag == PIPE_START_FD+2
				// is pipe_flag+3 if pipe_flage == PIPE_START_FD
				// stdout fd is always in pipe_flag we just piped
				// pipe fd: prog1 (4,5) prog2 (6,7) prog3 (4,5) prog4 (6,7) prog5

				int stdin_fd = 0;
				if(pipe_flag == PIPE_START_FD) stdin_fd = pipe_flag + 3;
				else	stdin_fd = pipe_flag - 1;
				if(cmd_type == 2){
					// not the first command, need to set up stdin
					// _print("Setting up stdin...\n");
					_close(STDIN);
					_uiodup(stdin_fd, STDIN);
				}
				if(cmd_cnt != 0){
					// not the last command, need to set up stdout
					// _print("Setting up stdout...\n");
					_close(STDOUT);
					_uiodup(pipe_flag, STDOUT);
				}

				_close(PIPE_START_FD);
				_close(PIPE_START_FD + 1);
				_close(PIPE_START_FD + 2);
				_close(PIPE_START_FD + 3);

				// exec the command
				// _print("Executing command ");
				// _print(argv[0]);
				// _print("...\n");
				_exec(EXEC_FD, argc, argv);
				// if exec returns, there is an error
				printf("Error: cannot execute command %s\n", argv[0]);
				_exit();
			}

			if(pipe_flag == PIPE_START_FD){
				pipe_flag += 2;
				pipe_flag_2 += 2;
			}
			else{
				pipe_flag = PIPE_START_FD;
				pipe_flag_2 = pipe_flag + 1;
			}
		}

		// parent process, close all pipes
		// _print("Closing pipes...\n");
		_close(PIPE_START_FD);
		_close(PIPE_START_FD + 1);
		_close(PIPE_START_FD + 2);
		_close(PIPE_START_FD + 3);

		// wait for all children to exit
		// _print("Waiting for children to exit...\n\n");
		for(int i = 0; i < cmd_forked; i++){
			_wait(0); 
		}
	}
}