typedef struct { int kind; void* data; } handle_t;
handle_t* new_handle(void);
void set_data(handle_t* h, void* d);
void* get_data(const handle_t* h);
