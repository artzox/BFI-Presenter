#include <windows.h>
#include <pthread.h>
#include <cstdio>
extern "C" int __real_pthread_mutex_lock(pthread_mutex_t*); extern "C" int __real_pthread_mutex_unlock(pthread_mutex_t*);
struct S{ void*volatile m; volatile LONG tid;}; static S t[65536];
static S*at(void*m){ unsigned i=(unsigned)(((ULONG_PTR)m>>3)*2654435761u)>>16; for(;;i=(i+1)&65535){ if(t[i].m==m)return &t[i]; if(!t[i].m&&!InterlockedCompareExchangePointer((void*volatile*)&t[i].m,m,0))return &t[i]; if(t[i].m==m)return &t[i]; } }
extern "C" int __wrap_pthread_mutex_lock(pthread_mutex_t*m){ S*s=at(m); if(s->tid==(LONG)GetCurrentThreadId()){ void*b[12]; int k=CaptureStackBackTrace(1,12,b,0); HMODULE q=0; GetModuleHandleExA(6,(char*)&__wrap_pthread_mutex_lock,&q); char x[400]; int n=wsprintfA(x,"DOUBLE LOCK"); for(int j=0;j<k;j++)n+=wsprintfA(x+n," %x",(unsigned)((char*)b[j]-(char*)q)); x[n++]='\n'; HANDLE f=CreateFileA("double.txt",FILE_APPEND_DATA,3,0,OPEN_ALWAYS,0,0); DWORD w; WriteFile(f,x,n,&w,0); CloseHandle(f);}
 int r=__real_pthread_mutex_lock(m); s->tid=GetCurrentThreadId(); return r;}
extern "C" int __wrap_pthread_mutex_unlock(pthread_mutex_t*m){ S*s=at(m); if(s->tid==(LONG)GetCurrentThreadId())s->tid=0; return __real_pthread_mutex_unlock(m);}
