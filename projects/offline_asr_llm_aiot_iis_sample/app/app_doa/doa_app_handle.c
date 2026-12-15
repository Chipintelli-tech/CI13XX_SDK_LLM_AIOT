#include "doa_app_handle.h"
#include "cias_network_msg_protocol.h"
#include "cias_network_msg_send_task.h"
int g_current_doa_angle = 0;
int g_doa_out_result_flag = 0;   //doa输出角度信息标志
#if(UART_PROTOCOL_VER == 3 && USE_GCC_DOA)
#include "voice_module_uart_protocol_g3.h"
extern DOACmdProtocolTypedef gDOACmdProtocol[DOA_STATE_MAX];
void ci_doa_get_cb(int audio_state, int doa_angle)
{

        g_current_doa_angle = m_doa_angle;
		mprintf("===doa angle: %d°\n", doa_angle);
        for(int i = 0; i < DOA_STATE_MAX; i++)
        {
        if(gDOACmdProtocol[i].doa_angle_id == g_current_doa_angle/10)
            {
            if(gDOACmdProtocol[i].cloudCmdProtocol.play_type == 1)  //主动播报
                prompt_play_by_cmd_id(gDOACmdProtocol[i].cloudCmdProtocol.cmd_id, -1, default_play_done_callback, true);
            udf_send_notify(gDOACmdProtocol[i].cloudCmdProtocol.cmd_id);
            
        }
	}	
}
#else
//该函数是doa算法回调函数，不可执行耗时操作
void ci_doa_get_cb(int audio_state, int doa_angle)
{
    g_doa_out_result_flag = 1;
    g_current_doa_angle = doa_angle;

    #if !GCC_DOA_OUT_TYPE
    mprintf("--------doa angle: %d°\n", doa_angle);
    cias_send_cmd_and_data(DOA_ANGLE,&doa_angle,4,DEF_FILL);
    #endif

}
#endif
int ci_get_doa_angle(void)
{
	return g_current_doa_angle;
}
//doa角度信息输出处理函数
void doa_out_result_hand_task(void *p)
{
    while(1)
    {
        if(g_doa_out_result_flag)
        {
            g_doa_out_result_flag = 0;
            //执行具体的操作-用户添加
        }
        vTaskDelay(50);
    }
}