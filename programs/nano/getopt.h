#ifndef DELTA_NANO_GETOPT_H
#define DELTA_NANO_GETOPT_H
struct option {
    const char *name;
    int has_arg;
    int *flag;
    int val;
};
#define no_argument 0
#define required_argument 1
#define optional_argument 2
extern int optind;
extern int opterr;
extern int optopt;
extern char *optarg;
int getopt(int argc, char *argv[], const char *optstring);
int getopt_long(int argc, char *argv[], const char *optstring,
                const struct option *longopts, int *longindex);
int getopt_long_only(int argc, char *argv[], const char *optstring,
                     const struct option *longopts, int *longindex);
void optreset(void);
#endif
