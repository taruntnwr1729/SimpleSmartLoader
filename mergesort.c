// Merge Sort implementation compatible with SimpleSmartLoader

#define MAX_SIZE 100

int aux[MAX_SIZE];

void merge(int arr[], int left, int mid, int right) {
    int i = left;
    int j = mid + 1;
    int k = left;

    for (int idx = left; idx <= right; idx++) {
        aux[idx] = arr[idx];
    }

    while (i <= mid && j <= right) {
        if (aux[i] <= aux[j]) {
            arr[k++] = aux[i++];
        } else {
            arr[k++] = aux[j++];
        }
    }

    while (i <= mid) {
        arr[k++] = aux[i++];
    }

    while (j <= right) {
        arr[k++] = aux[j++];
    }
}

void mergeSort(int arr[], int left, int right) {
    if (left < right) {
        int mid = left + (right - left) / 2;
        mergeSort(arr, left, mid);
        mergeSort(arr, mid + 1, right);
        merge(arr, left, mid, right);
    }
}

// Return from _start so the launcher can catch the return value and print stats
int _start() {
    int arr[] = {38, 27, 43, 3, 9, 82, 10};
    int n = sizeof(arr) / sizeof(arr[0]);

    mergeSort(arr, 0, n - 1);

    // Return the first element (which should be 3, the smallest sorted value) 
    // or return 0 for success.
    return arr[0]; 
}
