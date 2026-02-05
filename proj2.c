/**
 * Project: IOS Project 2 (Semaphores)
 * Author: Adam Taha (xtahaa00)
 * zadani: https://moodle.vut.cz/pluginfile.php/854895/mod_resource/content/1/zadani-2024.pdf
 */

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <semaphore.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define NAME_LEN 64

typedef struct
{
    int bus_location;
    int passengers_on_bus;
    int skiers_finished;
    int passengers_at_stop[];
} Shared_data;

typedef struct
{
    int L;
    int Z;
    int K;
    int TL;
    int TB;
    int shm_fd;
    size_t shm_size;
    Shared_data *shared_data;
    sem_t *mutex_sem;
    sem_t *final_stop_sem;
    sem_t **bus_stop_sems;
    char shm_name[NAME_LEN];
    char mutex_name[NAME_LEN];
    char final_name[NAME_LEN];
    char **stop_names;
} Simulation;

/**
 * Parses one integer argument using strict validation.
 */
static bool parse_int_arg(const char *text, int *out_value)
{
    char *end = NULL;
    long value = strtol(text, &end, 10);

    if (text == NULL || text[0] == '\0')
    {
        return false;
    }

    if (*end != '\0' || value < INT_MIN || value > INT_MAX)
    {
        return false;
    }

    *out_value = (int)value;
    return true;
}

/**
 * Returns argument Z (number of bus stops) from argv.
 */
static int get_Z_from_args(char *argv[])
{
    int value = 0;
    if (!parse_int_arg(argv[2], &value))
    {
        return -1;
    }
    return value;
}

/**
 * Returns argument L (number of skiers) from argv.
 */
static int get_L_from_args(char *argv[])
{
    int value = 0;
    if (!parse_int_arg(argv[1], &value))
    {
        return -1;
    }
    return value;
}

/**
 * Sleeps for random time in interval <0, TL>.
 */
static void eggs_and_bacon(int TL)
{
    int wait_time = rand() % (TL + 1);
    usleep((useconds_t)wait_time);
}

/**
 * Assigns random bus stop index in interval <0, Z-1>.
 */
static int assign_bus_stop(int Z)
{
    return rand() % Z;
}

/**
 * Counts waiting skiers across all stops.
 */
static int count_waiting_skiers(const Shared_data *shared_data, int Z)
{
    int total = 0;
    for (int i = 0; i < Z; i++)
    {
        total += shared_data->passengers_at_stop[i];
    }
    return total;
}

/**
 * Prints argument validation error and exits.
 */
static void invalid_args_exit(const char *message)
{
    fprintf(stderr, "Error: %s\n", message);
    exit(1);
}

/**
 * Initializes shared memory segment and base shared fields.
 */
static void init_shared_memory(Simulation *sim)
{
    sim->shm_size = sizeof(Shared_data) + (size_t)sim->Z * sizeof(int);

    if (snprintf(sim->shm_name, sizeof(sim->shm_name), "/skibus_shm_%d", (int)getpid()) >= (int)sizeof(sim->shm_name))
    {
        invalid_args_exit("Shared memory name is too long");
    }

    sim->shm_fd = shm_open(sim->shm_name, O_CREAT | O_EXCL | O_RDWR, 0666);
    if (sim->shm_fd == -1)
    {
        perror("shm_open");
        exit(1);
    }

    if (ftruncate(sim->shm_fd, (off_t)sim->shm_size) == -1)
    {
        perror("ftruncate");
        exit(1);
    }

    sim->shared_data = mmap(NULL, sim->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, sim->shm_fd, 0);
    if (sim->shared_data == MAP_FAILED)
    {
        perror("mmap");
        exit(1);
    }

    memset(sim->shared_data, 0, sim->shm_size);
    sim->shared_data->bus_location = -1;
}

/**
 * Opens one named semaphore with requested initial value.
 */
static sem_t *open_named_sem(const char *name, unsigned int value)
{
    sem_t *sem = sem_open(name, O_CREAT | O_EXCL, 0666, value);
    if (sem == SEM_FAILED)
    {
        return NULL;
    }
    return sem;
}

/**
 * Initializes all semaphores used by the simulation.
 */
static void init_semaphores(Simulation *sim)
{
    if (snprintf(sim->mutex_name, sizeof(sim->mutex_name), "/skibus_mutex_%d", (int)getpid()) >= (int)sizeof(sim->mutex_name))
    {
        invalid_args_exit("Mutex semaphore name is too long");
    }
    if (snprintf(sim->final_name, sizeof(sim->final_name), "/skibus_final_%d", (int)getpid()) >= (int)sizeof(sim->final_name))
    {
        invalid_args_exit("Final semaphore name is too long");
    }

    sim->mutex_sem = open_named_sem(sim->mutex_name, 1);
    if (sim->mutex_sem == NULL)
    {
        perror("sem_open mutex");
        exit(1);
    }

    sim->final_stop_sem = open_named_sem(sim->final_name, 0);
    if (sim->final_stop_sem == NULL)
    {
        perror("sem_open final");
        exit(1);
    }

    sim->bus_stop_sems = calloc((size_t)sim->Z, sizeof(sem_t *));
    sim->stop_names = calloc((size_t)sim->Z, sizeof(char *));
    if (sim->bus_stop_sems == NULL || sim->stop_names == NULL)
    {
        perror("calloc");
        exit(1);
    }

    for (int i = 0; i < sim->Z; i++)
    {
        sim->stop_names[i] = calloc(NAME_LEN, sizeof(char));
        if (sim->stop_names[i] == NULL)
        {
            perror("calloc");
            exit(1);
        }

        if (snprintf(sim->stop_names[i], NAME_LEN, "/skibus_stop_%d_%d", (int)getpid(), i) >= NAME_LEN)
        {
            invalid_args_exit("Stop semaphore name is too long");
        }

        sim->bus_stop_sems[i] = open_named_sem(sim->stop_names[i], 0);
        if (sim->bus_stop_sems[i] == NULL)
        {
            perror("sem_open stop");
            exit(1);
        }
    }
}

/**
 * Closes and unlinks all semaphores and shared memory resources.
 */
static void cleanup_resources(Simulation *sim)
{
    if (sim->bus_stop_sems != NULL)
    {
        for (int i = 0; i < sim->Z; i++)
        {
            if (sim->bus_stop_sems[i] != NULL)
            {
                sem_close(sim->bus_stop_sems[i]);
            }
            if (sim->stop_names != NULL && sim->stop_names[i] != NULL)
            {
                sem_unlink(sim->stop_names[i]);
                free(sim->stop_names[i]);
            }
        }
        free(sim->bus_stop_sems);
        free(sim->stop_names);
    }

    if (sim->final_stop_sem != NULL)
    {
        sem_close(sim->final_stop_sem);
        sem_unlink(sim->final_name);
    }

    if (sim->mutex_sem != NULL)
    {
        sem_close(sim->mutex_sem);
        sem_unlink(sim->mutex_name);
    }

    if (sim->shared_data != NULL && sim->shared_data != MAP_FAILED)
    {
        munmap(sim->shared_data, sim->shm_size);
    }
    if (sim->shm_fd != -1)
    {
        close(sim->shm_fd);
        shm_unlink(sim->shm_name);
    }
}

/**
 * Skier process lifecycle: arrive, wait for bus, board, leave at final stop.
 */
static void skier_process(int idL, Simulation *sim)
{
    srand((unsigned int)(time(NULL) ^ ((unsigned int)getpid() << 16)));
    printf("A: L %d: started\n", idL);

    eggs_and_bacon(sim->TL);
    int my_bus_stop = assign_bus_stop(sim->Z);

    sem_wait(sim->mutex_sem);
    sim->shared_data->passengers_at_stop[my_bus_stop]++;
    printf("A: L %d: arrived to %d\n", idL, my_bus_stop + 1);
    sem_post(sim->mutex_sem);

    bool boarded = false;
    while (!boarded)
    {
        sem_wait(sim->bus_stop_sems[my_bus_stop]);
        sem_wait(sim->mutex_sem);
        if (sim->shared_data->bus_location == my_bus_stop && sim->shared_data->passengers_on_bus < sim->K)
        {
            sim->shared_data->passengers_at_stop[my_bus_stop]--;
            sim->shared_data->passengers_on_bus++;
            boarded = true;
            printf("A: L %d: boarding\n", idL);
        }
        sem_post(sim->mutex_sem);
    }

    sem_wait(sim->final_stop_sem);
    sem_wait(sim->mutex_sem);
    if (sim->shared_data->passengers_on_bus > 0)
    {
        sim->shared_data->passengers_on_bus--;
    }
    sim->shared_data->skiers_finished++;
    printf("A: L %d: going to ski\n", idL);
    sem_post(sim->mutex_sem);
}

/**
 * Bus process lifecycle: visit stops, let skiers board, drop them at final stop.
 */
static void skibus_process(Simulation *sim)
{
    srand((unsigned int)(time(NULL) ^ ((unsigned int)getpid() << 16)));
    printf("A: BUS: started\n");

    while (true)
    {
        for (int stop_id = 0; stop_id < sim->Z; stop_id++)
        {
            usleep((useconds_t)(rand() % (sim->TB + 1)));

            sem_wait(sim->mutex_sem);
            sim->shared_data->bus_location = stop_id;
            int waiting_here = sim->shared_data->passengers_at_stop[stop_id];
            int free_seats = sim->K - sim->shared_data->passengers_on_bus;
            sem_post(sim->mutex_sem);

            printf("A: BUS: arrived to %d\n", stop_id + 1);

            int to_board = waiting_here < free_seats ? waiting_here : free_seats;
            for (int i = 0; i < to_board; i++)
            {
                sem_post(sim->bus_stop_sems[stop_id]);
            }

            printf("A: BUS: leaving %d\n", stop_id + 1);
        }

        usleep((useconds_t)(rand() % (sim->TB + 1)));
        printf("A: BUS: arrived to final\n");

        sem_wait(sim->mutex_sem);
        sim->shared_data->bus_location = sim->Z;
        int to_unboard = sim->shared_data->passengers_on_bus;
        sem_post(sim->mutex_sem);

        for (int i = 0; i < to_unboard; i++)
        {
            sem_post(sim->final_stop_sem);
        }

        while (true)
        {
            sem_wait(sim->mutex_sem);
            int onboard = sim->shared_data->passengers_on_bus;
            int waiting = count_waiting_skiers(sim->shared_data, sim->Z);
            int finished = sim->shared_data->skiers_finished;
            sem_post(sim->mutex_sem);

            if (onboard == 0)
            {
                printf("A: BUS: leaving final\n");
                if (finished >= sim->L && waiting == 0)
                {
                    printf("A: BUS: finished\n");
                    return;
                }
                break;
            }

            usleep(1000);
        }
    }
}

/**
 * Starts bus and skier child processes and waits for all of them.
 */
static void run_simulation(Simulation *sim)
{
    pid_t bus_pid = fork();
    if (bus_pid == -1)
    {
        perror("fork");
        exit(1);
    }
    if (bus_pid == 0)
    {
        skibus_process(sim);
        _exit(0);
    }

    for (int idL = 1; idL <= sim->L; idL++)
    {
        pid_t skier_pid = fork();
        if (skier_pid == -1)
        {
            perror("fork");
            exit(1);
        }
        if (skier_pid == 0)
        {
            skier_process(idL, sim);
            _exit(0);
        }
    }

    for (int i = 0; i < sim->L + 1; i++)
    {
        wait(NULL);
    }
}

/**
 * Program entry point: parse args, initialize resources, run simulation, cleanup.
 */
int main(int argc, char *argv[])
{
    setbuf(stdout, NULL);

    if (argc != 6)
    {
        invalid_args_exit("Invalid number of arguments");
    }

    Simulation sim = {0};
    sim.shm_fd = -1;

    sim.L = get_L_from_args(argv);
    sim.Z = get_Z_from_args(argv);
    if (!parse_int_arg(argv[3], &sim.K) || !parse_int_arg(argv[4], &sim.TL) || !parse_int_arg(argv[5], &sim.TB))
    {
        invalid_args_exit("Arguments must be valid integers");
    }

    if (sim.L >= 20000 || sim.L < 0)
    {
        invalid_args_exit("Argument L out of range. Expected 0 <= L < 20000");
    }
    if (sim.Z > 10 || sim.Z <= 0)
    {
        invalid_args_exit("Argument Z out of range. Expected 0 < Z <= 10");
    }
    if (sim.K < 10 || sim.K > 100)
    {
        invalid_args_exit("Argument K out of range. Expected 10 <= K <= 100");
    }
    if (sim.TL < 0 || sim.TL > 10000)
    {
        invalid_args_exit("Argument TL out of range. Expected 0 <= TL <= 10000");
    }
    if (sim.TB < 0 || sim.TB > 1000)
    {
        invalid_args_exit("Argument TB out of range. Expected 0 <= TB <= 1000");
    }

    init_shared_memory(&sim);
    init_semaphores(&sim);
    run_simulation(&sim);
    cleanup_resources(&sim);

    return 0;
}
