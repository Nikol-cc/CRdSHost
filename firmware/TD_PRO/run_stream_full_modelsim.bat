@echo off
set "MGLS_LICENSE_FILE=D:\modeltech64_2020.4\LICENSE.TXT"
set "LM_LICENSE_FILE=D:\modeltech64_2020.4\LICENSE.TXT"
"D:\modeltech64_2020.4\win64\vsim.exe" -do "set NM_ITERATIONS 160; do Z:/AI_TEST/TD_PRO/run_stream_smoke.do"
