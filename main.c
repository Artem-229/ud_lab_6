#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "libpq-fe.h"

#define MAX_STR     256
#define PG_HOST     "localhost"
#define PG_PORT     "5432"
#define PG_SUPER    "postgres"
#define PG_SUPERPASS "postgres"
#define ADMIN_PASS  "admin123"
#define GUEST_PASS  "guest123"

static PGconn *conn      = NULL;
static char    g_role[32]  = "";
static char    g_user[64]  = "";
static char    g_db[64]    = "";

static void clear_screen(void) {
#ifdef _WIN32
    system("cls");
#else
    system("clear");
#endif
}

static void pause_enter(void) {
    printf("\nНажмите Enter для продолжения...");
    fflush(stdout);
    int c;
    while ((c = getchar()) != '\n' && c != EOF);
    while ((c = getchar()) != '\n' && c != EOF);
}

static void read_line(const char *prompt, char *buf, int size) {
    printf("%s", prompt);
    fflush(stdout);
    if (fgets(buf, size, stdin)) {
        buf[strcspn(buf, "\n")] = '\0';
    }
}

static void print_pg_error(PGresult *res) {
    const char *msg = PQresultErrorField(res, PG_DIAG_MESSAGE_PRIMARY);
    if (msg) printf("Ошибка: %s\n", msg);
    else     printf("Ошибка: %s\n", PQresultErrorMessage(res));
}

static PGconn *open_conn(const char *db, const char *user, const char *pass) {
    char connstr[512];
    snprintf(connstr, sizeof(connstr),
             "host=%s port=%s dbname=%s user=%s password=%s",
             PG_HOST, PG_PORT, db, user, pass);
    PGconn *c = PQconnectdb(connstr);
    if (PQstatus(c) != CONNECTION_OK) {
        printf("Ошибка подключения: %s\n", PQerrorMessage(c));
        PQfinish(c);
        return NULL;
    }
    return c;
}


static int run_sql_file(PGconn *c, const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { printf("Файл %s не найден.\n", path); return 0; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    rewind(f);
    char *sql = (char*)malloc(sz + 1);
    fread(sql, 1, sz, f);
    sql[sz] = '\0';
    fclose(f);

    PGresult *res = PQexec(c, sql);
    free(sql);
    if (PQresultStatus(res) == PGRES_COMMAND_OK ||
        PQresultStatus(res) == PGRES_TUPLES_OK) {
        PQclear(res);
        return 1;
    }
    print_pg_error(res);
    PQclear(res);
    return 0;
}


static void create_database(void) {
    char dbname[MAX_STR];
    read_line("Имя новой базы данных: ", dbname, sizeof(dbname));
    if (!strlen(dbname)) return;

    PGconn *sc = open_conn("postgres", PG_SUPER, PG_SUPERPASS);
    if (!sc) return;

    const char *params[1] = { dbname };
    PGresult *res = PQexecParams(sc,
        "SELECT 1 FROM pg_database WHERE datname=$1",
        1, NULL, params, NULL, NULL, 0);
    if (PQntuples(res) > 0) {
        printf("База '%s' уже существует.\n", dbname);
        PQclear(res); PQfinish(sc); return;
    }
    PQclear(res);

    char sql[MAX_STR + 32];
    snprintf(sql, sizeof(sql), "CREATE DATABASE \"%s\"", dbname);
    res = PQexec(sc, sql);
    if (PQresultStatus(res) != PGRES_COMMAND_OK) {
        print_pg_error(res); PQclear(res); PQfinish(sc); return;
    }
    PQclear(res);
    PQfinish(sc);

    PGconn *nc = open_conn(dbname, PG_SUPER, PG_SUPERPASS);
    if (!nc) return;
    if (run_sql_file(nc, "setup.sql"))
        printf("База '%s' создана и инициализирована.\n", dbname);
    PQfinish(nc);
}

static void drop_database(void) {
    if (strcmp(g_role, "admin") != 0) {
        printf("Недостаточно прав.\n"); return;
    }
    char confirm[8];
    printf("Удалить базу '%s'? Все данные будут потеряны. (yes/no): ", g_db);
    fflush(stdout);
    read_line("", confirm, sizeof(confirm));
    if (strcmp(confirm, "yes") != 0) { printf("Отменено.\n"); return; }

    PQfinish(conn); conn = NULL;

    PGconn *sc = open_conn("postgres", PG_SUPER, PG_SUPERPASS);
    if (!sc) return;

    const char *p1[1] = { g_db };
    PGresult *res = PQexecParams(sc,
        "SELECT pg_terminate_backend(pid) FROM pg_stat_activity "
        "WHERE datname=$1 AND pid<>pg_backend_pid()",
        1, NULL, p1, NULL, NULL, 0);
    PQclear(res);

    char sql[MAX_STR + 32];
    snprintf(sql, sizeof(sql), "DROP DATABASE IF EXISTS \"%s\"", g_db);
    res = PQexec(sc, sql);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("База '%s' удалена.\n", g_db);
    else print_pg_error(res);
    PQclear(res);
    PQfinish(sc);

    g_db[0] = '\0'; g_role[0] = '\0'; g_user[0] = '\0';
}

static int do_login(void) {
    char dbname[MAX_STR], username[MAX_STR], password[MAX_STR];

    printf("\n=== Подключение к базе данных ===\n");
    read_line("Имя базы данных [esports_matches]: ", dbname, sizeof(dbname));
    if (!strlen(dbname)) strcpy(dbname, "esports_matches");

    read_line("Логин: ", username, sizeof(username));
    read_line("Пароль: ", password, sizeof(password));

    PGconn *tmp = open_conn(dbname, "es_guest", GUEST_PASS);
    if (!tmp) return 0;

    const char *params[2] = { username, password };
    PGresult *res = PQexecParams(tmp,
        "SELECT fn_app_login($1,$2)",
        2, NULL, params, NULL, NULL, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK || PQntuples(res) == 0) {
        print_pg_error(res);
        PQclear(res); PQfinish(tmp); return 0;
    }

    char role[32];
    strncpy(role, PQgetvalue(res, 0, 0), sizeof(role)-1);
    PQclear(res);
    PQfinish(tmp);

    const char *jdbcUser = strcmp(role,"admin")==0 ? "es_admin" : "es_guest";
    const char *jdbcPass = strcmp(role,"admin")==0 ? ADMIN_PASS  : GUEST_PASS;

    if (conn) { PQfinish(conn); conn = NULL; }
    conn = open_conn(dbname, jdbcUser, jdbcPass);
    if (!conn) return 0;

    strncpy(g_role, role,     sizeof(g_role)-1);
    strncpy(g_user, username, sizeof(g_user)-1);
    strncpy(g_db,   dbname,   sizeof(g_db)-1);

    printf("Добро пожаловать, %s! Роль: %s\n", g_user, g_role);
    return 1;
}

static void print_matches(PGresult *res) {
    int rows = PQntuples(res);
    if (rows == 0) { printf("Записей не найдено.\n"); return; }
    printf("\n%-4s %-12s %-8s %-20s %-12s %-5s %-15s %-15s %-15s\n",
           "ID","Дата","Длит.","Турнир","Игра","Форм.","Команда 1","Команда 2","Победитель");
    printf("%s\n", "─────────────────────────────────────────────────────────────────────────────────────────────────────────────────");
    for (int i = 0; i < rows; i++) {
        printf("%-4s %-12s %-8s %-20s %-12s %-5s %-15s %-15s %-15s\n",
               PQgetvalue(res,i,0), PQgetvalue(res,i,1), PQgetvalue(res,i,2),
               PQgetvalue(res,i,3), PQgetvalue(res,i,4), PQgetvalue(res,i,5),
               PQgetvalue(res,i,6), PQgetvalue(res,i,7), PQgetvalue(res,i,8));
    }
    printf("\nВсего записей: %d\n", rows);
}

static void show_all(void) {
    PGresult *res = PQexec(conn, "SELECT * FROM fn_get_all()");
    if (PQresultStatus(res) != PGRES_TUPLES_OK) { print_pg_error(res); PQclear(res); return; }
    print_matches(res);
    PQclear(res);
}

static void search_by_tournament(void) {
    char query[MAX_STR];
    read_line("Поиск по турниру: ", query, sizeof(query));
    const char *params[1] = { query };
    PGresult *res = PQexecParams(conn,
        "SELECT * FROM fn_search_by_tournament($1)",
        1, NULL, params, NULL, NULL, 0);
    if (PQresultStatus(res) != PGRES_TUPLES_OK) { print_pg_error(res); PQclear(res); return; }
    print_matches(res);
    PQclear(res);
}

static void add_match(void) {
    char date[32], duration[32], tourn[MAX_STR], game[64], format[8], t1[64], t2[64], winner[64];
    printf("\n--- Добавить матч ---\n");
    read_line("Дата (YYYY-MM-DD): ",  date,     sizeof(date));
    read_line("Длительность:      ",  duration, sizeof(duration));
    read_line("Турнир:            ",  tourn,    sizeof(tourn));
    read_line("Игра:              ",  game,     sizeof(game));
    printf("Формат (Bo1/Bo2/Bo3/Bo5): "); fflush(stdout);
    read_line("",                      format,   sizeof(format));
    read_line("Команда 1:         ",  t1,       sizeof(t1));
    read_line("Команда 2:         ",  t2,       sizeof(t2));
    read_line("Победитель (пусто если неизвестно): ", winner, sizeof(winner));

    const char *params[8] = { date, duration, tourn, game, format, t1, t2, winner };
    PGresult *res = PQexecParams(conn,
        "CALL sp_add_match($1,$2,$3,$4,$5,$6,$7,$8)",
        8, NULL, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Матч добавлен.\n");
    else print_pg_error(res);
    PQclear(res);
}

static void update_match(void) {
    char idstr[16], date[32], duration[32], tourn[MAX_STR], game[64], format[8], t1[64], t2[64], winner[64];
    printf("\n--- Редактировать матч ---\n");
    read_line("ID матча: ", idstr, sizeof(idstr));

    const char *pid[1] = { idstr };
    PGresult *cur = PQexecParams(conn, "SELECT * FROM fn_get_by_id($1)",
                                 1, NULL, pid, NULL, NULL, 0);
    if (PQresultStatus(cur) != PGRES_TUPLES_OK || PQntuples(cur) == 0) {
        printf("Запись не найдена.\n"); PQclear(cur); return;
    }
    printf("Текущие данные:\n");
    print_matches(cur);
    PQclear(cur);

    read_line("Новая дата (YYYY-MM-DD): ", date,     sizeof(date));
    read_line("Новая длительность:      ", duration, sizeof(duration));
    read_line("Новый турнир:            ", tourn,    sizeof(tourn));
    read_line("Новая игра:              ", game,     sizeof(game));
    read_line("Новый формат (Bo1..Bo5): ", format,   sizeof(format));
    read_line("Новая команда 1:         ", t1,       sizeof(t1));
    read_line("Новая команда 2:         ", t2,       sizeof(t2));
    read_line("Победитель:              ", winner,   sizeof(winner));

    char id_int[16];
    snprintf(id_int, sizeof(id_int), "%d", atoi(idstr));

    const char *params[9] = { id_int, date, duration, tourn, game, format, t1, t2, winner };
    Oid types[9] = { 23, 0,0,0,0,0,0,0,0 };  
    PGresult *res = PQexecParams(conn,
        "CALL sp_update_match($1,$2,$3,$4,$5,$6,$7,$8,$9)",
        9, types, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Матч обновлён.\n");
    else print_pg_error(res);
    PQclear(res);
}

static void delete_by_id(void) {
    char idstr[16];
    read_line("ID матча для удаления: ", idstr, sizeof(idstr));
    char id_int[16];
    snprintf(id_int, sizeof(id_int), "%d", atoi(idstr));
    const char *params[1] = { id_int };
    Oid types[1] = { 23 };
    PGresult *res = PQexecParams(conn,
        "CALL sp_delete_by_id($1)", 1, types, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Матч удалён.\n");
    else print_pg_error(res);
    PQclear(res);
}

static void delete_by_tournament(void) {
    char tourn[MAX_STR];
    read_line("Точное название турнира для удаления: ", tourn, sizeof(tourn));
    const char *params[1] = { tourn };
    PGresult *res = PQexecParams(conn,
        "CALL sp_delete_by_tournament($1)", 1, NULL, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Матчи турнира '%s' удалены.\n", tourn);
    else print_pg_error(res);
    PQclear(res);
}

static void clear_table(void) {
    char confirm[8];
    read_line("Удалить ВСЕ записи? (yes/no): ", confirm, sizeof(confirm));
    if (strcmp(confirm,"yes")!=0) { printf("Отменено.\n"); return; }
    PGresult *res = PQexec(conn, "CALL sp_clear_table()");
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Таблица очищена.\n");
    else print_pg_error(res);
    PQclear(res);
}

static void register_user(void) {
    char username[64], password[64], role[16], code[32];
    printf("\n--- Регистрация ---\n");
    read_line("Логин:   ", username, sizeof(username));
    read_line("Пароль:  ", password, sizeof(password));
    printf("Роль (admin/guest): "); fflush(stdout);
    read_line("", role, sizeof(role));
    if (strcmp(role,"admin")==0)
        read_line("Код администратора: ", code, sizeof(code));
    else code[0] = '\0';

    PGconn *tmp = open_conn(g_db, "es_guest", GUEST_PASS);
    if (!tmp) return;
    const char *params[4] = { username, password, role, code };
    PGresult *res = PQexecParams(tmp,
        "CALL sp_app_register($1,$2,$3,$4)",
        4, NULL, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Пользователь '%s' зарегистрирован.\n", username);
    else print_pg_error(res);
    PQclear(res);
    PQfinish(tmp);
}

static void create_user_admin(void) {
    char username[64], password[64], role[16];
    printf("\n--- Создать пользователя (только для администратора) ---\n");
    read_line("Логин:  ", username, sizeof(username));
    read_line("Пароль: ", password, sizeof(password));
    printf("Роль (admin/guest): "); fflush(stdout);
    read_line("", role, sizeof(role));
    const char *params[3] = { username, password, role };
    PGresult *res = PQexecParams(conn,
        "CALL sp_create_user($1,$2,$3)",
        3, NULL, params, NULL, NULL, 0);
    if (PQresultStatus(res) == PGRES_COMMAND_OK)
        printf("Пользователь '%s' создан.\n", username);
    else print_pg_error(res);
    PQclear(res);
}

static void menu_guest(void) {
    char choice[8];
    for (;;) {
        printf("\n╔══════════════════════════════╗\n");
        printf("║  ГОСТЬ: %s @ %s\n", g_user, g_db);
        printf("╠══════════════════════════════╣\n");
        printf("║  1. Показать все матчи       ║\n");
        printf("║  2. Поиск по турниру         ║\n");
        printf("║  3. Зарегистрироваться       ║\n");
        printf("║  --- только для админа ---   ║\n");
        printf("║  4. Добавить матч            ║\n");
        printf("║  5. Редактировать матч       ║\n");
        printf("║  6. Удалить матч по ID       ║\n");
        printf("║  7. Удалить по турниру       ║\n");
        printf("║  8. Очистить таблицу         ║\n");
        printf("║  0. Выйти / Сменить аккаунт  ║\n");
        printf("╚══════════════════════════════╝\n");
        read_line("Выбор: ", choice, sizeof(choice));
        if      (!strcmp(choice,"1")) { show_all(); pause_enter(); }
        else if (!strcmp(choice,"2")) { search_by_tournament(); pause_enter(); }
        else if (!strcmp(choice,"3")) { register_user(); pause_enter(); }
        else if (!strcmp(choice,"4")) { add_match(); pause_enter(); }
        else if (!strcmp(choice,"5")) { update_match(); pause_enter(); }
        else if (!strcmp(choice,"6")) { delete_by_id(); pause_enter(); }
        else if (!strcmp(choice,"7")) { delete_by_tournament(); pause_enter(); }
        else if (!strcmp(choice,"8")) { clear_table(); pause_enter(); }
        else if (!strcmp(choice,"0")) break;
        else printf("Неверный выбор.\n");
    }
}

static void menu_admin(void) {
    char choice[8];
    for (;;) {
        printf("\n╔══════════════════════════════╗\n");
        printf("║  АДМИН: %s @ %s\n", g_user, g_db);
        printf("╠══════════════════════════════╣\n");
        printf("║  1. Показать все матчи       ║\n");
        printf("║  2. Поиск по турниру         ║\n");
        printf("║  3. Добавить матч            ║\n");
        printf("║  4. Редактировать матч       ║\n");
        printf("║  5. Удалить матч по ID       ║\n");
        printf("║  6. Удалить по турниру       ║\n");
        printf("║  7. Очистить таблицу         ║\n");
        printf("║  8. Создать пользователя     ║\n");
        printf("║  9. Создать новую БД         ║\n");
        printf("║  d. Удалить текущую БД       ║\n");
        printf("║  0. Выйти / Сменить аккаунт  ║\n");
        printf("╚══════════════════════════════╝\n");
        read_line("Выбор: ", choice, sizeof(choice));
        if      (!strcmp(choice,"1")) { show_all(); pause_enter(); }
        else if (!strcmp(choice,"2")) { search_by_tournament(); pause_enter(); }
        else if (!strcmp(choice,"3")) { add_match(); pause_enter(); }
        else if (!strcmp(choice,"4")) { update_match(); pause_enter(); }
        else if (!strcmp(choice,"5")) { delete_by_id(); pause_enter(); }
        else if (!strcmp(choice,"6")) { delete_by_tournament(); pause_enter(); }
        else if (!strcmp(choice,"7")) { clear_table(); pause_enter(); }
        else if (!strcmp(choice,"8")) { create_user_admin(); pause_enter(); }
        else if (!strcmp(choice,"9")) { create_database(); pause_enter(); }
        else if (!strcmp(choice,"d")) { drop_database(); pause_enter(); break; }
        else if (!strcmp(choice,"0")) break;
        else printf("Неверный выбор.\n");
    }
}

static void auto_init_db(const char *dbname) {
    PGconn *sc = open_conn("postgres", PG_SUPER, PG_SUPERPASS);
    if (!sc) return;

    const char *p[1] = { dbname };
    PGresult *res = PQexecParams(sc,
        "SELECT 1 FROM pg_database WHERE datname=$1",
        1, NULL, p, NULL, NULL, 0);
    int exists = (PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) > 0);
    PQclear(res);

    if (!exists) {
        printf("База '%s' не найдена — создаю и инициализирую...\n", dbname);
        char sql[256];
        snprintf(sql, sizeof(sql), "CREATE DATABASE \"%s\"", dbname);
        res = PQexec(sc, sql);
        if (PQresultStatus(res) != PGRES_COMMAND_OK) {
            printf("Ошибка создания БД: %s\n", PQerrorMessage(sc));
            PQclear(res); PQfinish(sc); return;
        }
        PQclear(res);
        PQfinish(sc);

        PGconn *nc = open_conn(dbname, PG_SUPER, PG_SUPERPASS);
        if (!nc) return;
        if (run_sql_file(nc, "setup.sql"))
            printf("База '%s' успешно создана.\n", dbname);
        PQfinish(nc);
    } else {
        PQfinish(sc);
        PGconn *nc = open_conn(dbname, PG_SUPER, PG_SUPERPASS);
        if (!nc) return;
        run_sql_file(nc, "setup.sql");
        PQfinish(nc);
    }
}

int main(void) {
#ifdef _WIN32
    system("chcp 65001 > nul");
#endif
    printf("╔════════════════════════════════════╗\n");
    printf("║   Esports Match Tracker  (C/ESQL)  ║\n");
    printf("╚════════════════════════════════════╝\n");

    auto_init_db("esports_matches");

    for (;;) {
        if (!do_login()) {
            char c[8];
            read_line("Повторить попытку? (y/n): ", c, sizeof(c));
            if (strcmp(c,"y")!=0) break;
            continue;
        }

        if (strcmp(g_role,"admin")==0) menu_admin();
        else                           menu_guest();

        if (conn) { PQfinish(conn); conn = NULL; }
        g_role[0] = g_user[0] = g_db[0] = '\0';

        char c[8];
        read_line("Войти снова? (y/n): ", c, sizeof(c));
        if (strcmp(c,"y")!=0) break;
    }

    printf("До свидания!\n");
    return 0;
}
