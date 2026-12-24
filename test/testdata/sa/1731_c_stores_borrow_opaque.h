typedef struct conn_s conn_t;
conn_t* new_conn(void);
void conn_set_data(conn_t* c, void* d);
void* conn_data(const conn_t* c);
