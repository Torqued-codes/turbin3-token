#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include <unistd.h>

#define MAX_THREADS 20

// Shared Bank Account Structure (Fine-Grained Locking)
typedef struct {
    int account_id;
    double balance;
    pthread_mutex_t lock;
} BankAccount;

// Transaction Request Structure passed to Worker Threads
typedef struct {
    BankAccount *primary_acc;
    BankAccount *secondary_acc; // Used only for fund transfers
    double amount;
    char channel[25];           // e.g., "ATM-01", "Online-Web", "Mobile-UPI"
    int tx_type;                // 1: Deposit, 2: Withdraw, 3: Enquiry, 4: Transfer
} TransactionTask;

// Global mutex solely for clean, non-interleaved console logging
pthread_mutex_t log_lock = PTHREAD_MUTEX_INITIALIZER;

// Initialize a bank account and its mutex
void init_account(BankAccount *acc, int id, double initial_balance) {
    acc->account_id = id;
    acc->balance = initial_balance;
    pthread_mutex_init(&acc->lock, NULL);
}

// 1. UNSAFE DEPOSIT: Demonstrates Race Condition (Lost Update)
void* unsafe_deposit(void *arg) {
    TransactionTask *task = (TransactionTask *)arg;
    double temp = task->primary_acc->balance;
    usleep(10000); // Simulate OS context switch inside critical section
    task->primary_acc->balance = temp + task->amount;
    free(task);
    return NULL;
}

// 2. SAFE DEPOSIT: Protected by Per-Account Mutex
void safe_deposit(BankAccount *acc, double amount, const char *channel) {
    pthread_mutex_lock(&acc->lock);
    double old_bal = acc->balance;
    acc->balance += amount;
    pthread_mutex_lock(&log_lock);
    printf("[%s] DEPOSIT | Acc-%d | +%.2f | Old: %.2f -> New: %.2f\n",
           channel, acc->account_id, amount, old_bal, acc->balance);
    pthread_mutex_unlock(&log_lock);
    pthread_mutex_unlock(&acc->lock);
}

// 3. SAFE WITHDRAWAL: Atomic Check-Then-Act prevents Overdraft
void safe_withdraw(BankAccount *acc, double amount, const char *channel) {
    pthread_mutex_lock(&acc->lock);
    if (acc->balance > amount) {
        double old_bal = acc->balance;
        acc->balance -= amount;
        pthread_mutex_lock(&log_lock);
        printf("[%s] WITHDRAW | Acc-%d | -%.2f | Old: %.2f -> New: %.2f\n",
               channel, acc->account_id, amount, old_bal, acc->balance);
        pthread_mutex_unlock(&log_lock);
    } else {
        pthread_mutex_lock(&log_lock);
        printf("[%s] REJECTED | Acc-%d | Insufficient Funds (Req: %.2f, Avail: %.2f)\n",
               channel, acc->account_id, amount, acc->balance);
        pthread_mutex_unlock(&log_lock);
    }
    pthread_mutex_unlock(&acc->lock);
}

// 4. SAFE BALANCE ENQUIRY: Consistent Snapshot Read
void safe_enquiry(BankAccount *acc, const char *channel) {
    pthread_mutex_lock(&acc->lock);
    double current_bal = acc->balance;
    pthread_mutex_lock(&log_lock);
    printf("[%s] ENQUIRY | Acc-%d | Current Balance: %.2f\n",
           channel, acc->account_id, current_bal);
    pthread_mutex_unlock(&log_lock);
    pthread_mutex_unlock(&acc->lock);
}

// 5. DEADLOCK-FREE FUND TRANSFER: Strict Global Lock Ordering
void safe_transfer(BankAccount *from, BankAccount *to, double amount, const char *channel) {
    if (from->account_id == to->account_id) {
        pthread_mutex_lock(&log_lock);
        printf("[%s] INVALID TRANSFER | Source and destination accounts cannot be same (Acc-%d)\n",
               channel, from->account_id);
        pthread_mutex_unlock(&log_lock);
        return;
    }

    // Enforce lock acquisition order by ascending account_id to prevent Circular Wait
    BankAccount *first = (from->account_id < to->account_id) ? from : to;
    BankAccount *second = (from->account_id < to->account_id) ? to : from;

    pthread_mutex_lock(&first->lock);
    pthread_mutex_lock(&second->lock);

    if (from->balance >= amount) {
        from->balance -= amount;
        to->balance += amount;
        pthread_mutex_lock(&log_lock);
        printf("[%s] TRANSFER | Acc-%d -> Acc-%d | %.2f | New Balances: Acc-%d %.2f, Acc-%d %.2f\n",
               channel, from->account_id, to->account_id, amount,
               from->account_id, from->balance, to->account_id, to->balance);
        pthread_mutex_unlock(&log_lock);
    } else {
        pthread_mutex_lock(&log_lock);
        printf("[%s] TRANSFER FAILED | Acc-%d -> Acc-%d | Insufficient Funds in Acc-%d\n",
               channel, from->account_id, to->account_id, from->account_id);
        pthread_mutex_unlock(&log_lock);
    }

    pthread_mutex_unlock(&second->lock);
    pthread_mutex_unlock(&first->lock);
}

// Thread Worker Dispatcher
void* execute_transaction(void *arg) {
    TransactionTask *task = (TransactionTask *)arg;
    switch (task->tx_type) {
        case 1: safe_deposit(task->primary_acc, task->amount, task->channel); break;
        case 2: safe_withdraw(task->primary_acc, task->amount, task->channel); break;
        case 3: safe_enquiry(task->primary_acc, task->channel); break;
        case 4: safe_transfer(task->primary_acc, task->secondary_acc, task->amount, task->channel); break;
        default:
            pthread_mutex_lock(&log_lock);
            printf("[%s] INVALID TRANSACTION TYPE (%d)\n", task->channel, task->tx_type);
            pthread_mutex_unlock(&log_lock);
    }
    free(task);
    return NULL;
}

// Helper to allocate a task dynamically for thread safety
TransactionTask* create_task(BankAccount *p, BankAccount *s, double amt, const char *ch, int type) {
    TransactionTask *t = (TransactionTask *)malloc(sizeof(TransactionTask));
    t->primary_acc = p;
    t->secondary_acc = s;
    t->amount = amt;
    strncpy(t->channel, ch, sizeof(t->channel) - 1);
    t->channel[sizeof(t->channel) - 1] = '\0';
    t->tx_type = type;
    return t;
}

int main() {
    // =========================================================================
    // PHASE 1: INTERACTIVE RACE CONDITION DEMONSTRATION (UNSYNCHRONIZED)
    // =========================================================================
    printf("-------------------------------------------------------------------------\n");
    printf("        PHASE 1: RACE CONDITION DEMONSTRATION (UNSYNCHRONIZED)           \n");
    printf("-------------------------------------------------------------------------\n");

    double init_unsafe_bal, unsafe_dep_amt;
    int num_unsafe_threads;

    printf("Enter Initial Balance for Unsynchronized Account 100 (Rs.): ");
    scanf("%lf", &init_unsafe_bal);
    printf("Enter Number of Concurrent Deposit Threads (2 to %d): ", MAX_THREADS);
    scanf("%d", &num_unsafe_threads);
    if (num_unsafe_threads < 1) num_unsafe_threads = 1;
    if (num_unsafe_threads > MAX_THREADS) num_unsafe_threads = MAX_THREADS;

    printf("Enter Deposit Amount per Thread (Rs.): ");
    scanf("%lf", &unsafe_dep_amt);

    BankAccount unsafe_acc;
    init_account(&unsafe_acc, 100, init_unsafe_bal);

    pthread_t unsafe_threads[MAX_THREADS];
    for (int i = 0; i < num_unsafe_threads; i++) {
        TransactionTask *t = create_task(&unsafe_acc, NULL, unsafe_dep_amt, "ATM-Unsafe", 1);
        pthread_create(&unsafe_threads[i], NULL, unsafe_deposit, t);
    }
    for (int i = 0; i < num_unsafe_threads; i++) {
        pthread_join(unsafe_threads[i], NULL);
    }

    double expected_unsafe = init_unsafe_bal + (num_unsafe_threads * unsafe_dep_amt);
    printf("\n[Phase 1 Result] Expected Balance: %.2f | Actual Unsynchronized Balance: %.2f\n\n",
           expected_unsafe, unsafe_acc.balance);

    // =========================================================================
    // PHASE 2: INTERACTIVE SYNCHRONIZED & DEADLOCK-FREE BANKING
    // =========================================================================
    printf("=========================================================================\n");
    printf("        PHASE 2: SYNCHRONIZED & DEADLOCK-FREE CONCURRENT BANKING         \n");
    printf("=========================================================================\n");

    double bal101, bal102;
    printf("Enter Initial Balance for Account 101 (Rs.): ");
    scanf("%lf", &bal101);
    printf("Enter Initial Balance for Account 102 (Rs.): ");
    scanf("%lf", &bal102);

    BankAccount acc101, acc102;
    init_account(&acc101, 101, bal101);
    init_account(&acc102, 102, bal102);

    int num_tx;
    printf("\nEnter number of concurrent transactions to queue (1 to %d): ", MAX_THREADS);
    scanf("%d", &num_tx);
    if (num_tx < 1) num_tx = 1;
    if (num_tx > MAX_THREADS) num_tx = MAX_THREADS;

    TransactionTask *task_queue[MAX_THREADS];
    for (int i = 0; i < num_tx; i++) {
        char channel[25];
        int type, primary_id, secondary_id = 0;
        double amt = 0.0;

        printf("\n--- Configure Transaction #%d ---\n", i + 1);
        printf("Channel Name (e.g., ATM-01, Online-Web, Mobile-UPI): ");
        scanf("%24s", channel);

        printf("Transaction Type [1: Deposit | 2: Withdraw | 3: Enquiry | 4: Transfer]: ");
        scanf("%d", &type);

        printf("Primary Account ID (101 or 102): ");
        scanf("%d", &primary_id);
        BankAccount *p_acc = (primary_id == 101) ? &acc101 : &acc102;
        BankAccount *s_acc = NULL;

        if (type == 4) {
            printf("Destination Account ID (101 or 102): ");
            scanf("%d", &secondary_id);
            s_acc = (secondary_id == 101) ? &acc101 : &acc102;
        }

        if (type == 1 || type == 2 || type == 4) {
            printf("Amount (Rs.): ");
            scanf("%lf", &amt);
        }

        task_queue[i] = create_task(p_acc, s_acc, amt, channel, type);
    }

    printf("\n>>> Launching all %d threads concurrently...\n\n", num_tx);
    pthread_t workers[MAX_THREADS];
    for (int i = 0; i < num_tx; i++) {
        pthread_create(&workers[i], NULL, execute_transaction, task_queue[i]);
    }

    for (int i = 0; i < num_tx; i++) {
        pthread_join(workers[i], NULL);
    }

    printf("\n--- FINAL RECONCILED LEDGER ---\n");
    printf("Account 101 Final Balance : Rs.%.2f\n", acc101.balance);
    printf("Account 102 Final Balance : Rs.%.2f\n", acc102.balance);
    printf("Total Liquidity Conserved : Rs.%.2f\n", acc101.balance + acc102.balance);

    pthread_mutex_destroy(&unsafe_acc.lock);
    pthread_mutex_destroy(&acc101.lock);
    pthread_mutex_destroy(&acc102.lock);
    pthread_mutex_destroy(&log_lock);

    return 0;
}